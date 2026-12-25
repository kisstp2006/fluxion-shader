// SPDX-License-Identifier: MIT OR Apache-2.0

//! What comes out: what every target wrote, and what a program has to know to
//! bind it.
//!
//! The four languages, two stages each, in the shape
//! [Fluxion RHI](https://github.com/kisstp2006/fluxion-rhi) takes them - and
//! beside them the numbers a pipeline is described with, so that a location,
//! a slot and a name are written down once, in the shader, and read back from
//! it rather than repeated. Handed over whole, the one shader runs on every
//! backend, and nothing in the program asks which one it is on:
//!
//! ```zig
//! var module = try shader.compile(gpa, source, &log);
//! defer module.deinit();
//!
//! const handle = try device.createShader(.{
//!     .glsl = .{ .vertex = module.glsl.vertex, .fragment = module.glsl.fragment },
//!     .glsl_es = .{ .vertex = module.glsl_es.vertex, .fragment = module.glsl_es.fragment },
//!     .hlsl = .{ .vertex = module.hlsl.vertex, .fragment = module.hlsl.fragment },
//!     .spirv = .{ .vertex = module.spirv.vertex, .fragment = module.spirv.fragment },
//! });
//! ```
//!
//! **`glsl`, `glsl_es`, `hlsl` and `spirv` are four of the rows of
//! `output`.** The targets are a table (see `target`), and what each one
//! wrote is in `outputs` at the position of its id; `output(id)` reads it, as
//! text or as binary words. The four fields are there because every caller
//! wants them and should not have to ask for them by id. A target that was
//! not asked for leaves its field empty and its output `.none`.
//!
//! Everything in here is owned by the module and dies with `deinit`.

const std = @import("std");
const ast = @import("ast.zig");
const target = @import("target.zig");
const c = @import("c_api");

const Module = @This();

/// One language's stages. Each is null-terminated, because every shader
/// compiler in both worlds takes a C string; a stage the source does not
/// have is empty.
pub const Sources = struct {
    vertex: [:0]const u8,
    fragment: [:0]const u8,
    compute: [:0]const u8 = "",
    task: [:0]const u8 = "",
    mesh: [:0]const u8 = "",

    pub fn of(self: Sources, stage: target.Stage) [:0]const u8 {
        return switch (stage) {
            .vertex => self.vertex,
            .fragment => self.fragment,
            .compute => self.compute,
            .task => self.task,
            .mesh => self.mesh,
        };
    }
};

/// One binary target's stages: SPIR-V, or whatever a words emitter makes.
pub const Words = struct {
    vertex: []const u32,
    fragment: []const u32,
    compute: []const u32 = &.{},
    task: []const u32 = &.{},
    mesh: []const u32 = &.{},

    pub fn of(self: Words, stage: target.Stage) []const u32 {
        return switch (stage) {
            .vertex => self.vertex,
            .fragment => self.fragment,
            .compute => self.compute,
            .task => self.task,
            .mesh => self.mesh,
        };
    }

    /// The vertex stage as the bytes a driver's create-shader call takes.
    /// The slice is four-byte aligned, which `vkCreateShaderModule` needs and
    /// a cast from `[]u8` would not promise.
    pub fn vertexBytes(self: Words) []align(4) const u8 {
        return std.mem.sliceAsBytes(self.vertex);
    }

    pub fn fragmentBytes(self: Words) []align(4) const u8 {
        return std.mem.sliceAsBytes(self.fragment);
    }
};

/// One container per stage: DXIL, signed, as `CreateGraphicsPipelineState`
/// and its kin take it.
pub const Binaries = struct {
    vertex: []const u8 = &.{},
    fragment: []const u8 = &.{},
    compute: []const u8 = &.{},
    task: []const u8 = &.{},
    mesh: []const u8 = &.{},

    pub fn of(self: Binaries, stage: target.Stage) []const u8 {
        return switch (stage) {
            .vertex => self.vertex,
            .fragment => self.fragment,
            .compute => self.compute,
            .task => self.task,
            .mesh => self.mesh,
        };
    }
};

/// What one target produced.
pub const Output = union(enum) {
    /// The target was not asked for, or the id is not a row of the table.
    none,
    text: Sources,
    words: Words,
    bytes: Binaries,
};

/// Somewhere in the source: bytes from its start, and the line and the
/// column, in characters, from one. All nought where nothing is said.
pub const Place = c.fx_shader_place;

/// `[[range(0, 1), name("Roughness")]]` before a declaration is two of these.
/// The compiler knows none of them and changes nothing by them: they are for
/// whoever reads the module, who says so, at `place`, of one it does not know.
pub const Hint = struct {
    name: []const u8,
    arguments: []const Argument,
    place: Place,

    pub const Argument = struct {
        kind: enum(u32) { number, text, word },
        /// A number's; nought for the others.
        number: f32,
        /// A text without its quotes, a word, a number as it is written.
        text: []const u8,
        place: Place,
    };
};

/// What the source says of something it declares, beside what it is.
pub const About = struct {
    /// In the order they are written.
    hints: []const Hint = &.{},
    /// With `Options.describe`: the comment right above, a line of it to a
    /// line, without what marks it as one.
    comment: []const u8 = "",
    /// With `Options.describe`: where the declared name is, or a stage's word.
    place: Place = .{ .offset = 0, .line = 0, .column = 0 },

    /// The first hint of that name, or null.
    pub fn hint(self: About, name: []const u8) ?Hint {
        for (self.hints) |each| if (std.mem.eql(u8, each.name, name)) return each;
        return null;
    }
};

pub const Parameter = struct {
    name: []const u8,
    ty: ast.Type,
    about: About = .{},
};

/// A function the source has, whether a stage calls it or not.
pub const Function = struct {
    name: []const u8,
    /// `void` for one that gives nothing back.
    returns: ast.Type,
    parameters: []const Parameter,
    /// All of it, from its type to its closing brace: bytes of the source.
    source_offset: u32,
    source_length: u32,
    about: About = .{},
};

pub const Attribute = struct {
    name: []const u8,
    ty: ast.Type,
    /// `layout(location = n)` on one backend, `ATTRn` on the other.
    location: u32,
    about: About = .{},
};

pub const Field = struct {
    name: []const u8,
    /// The type of the field, or of each element of an array.
    ty: ast.Type,
    /// How many elements, for an array, each `ty.strideInArray()` bytes from
    /// the next; nought for one value.
    count: u32 = 0,
    /// Bytes from the start of the block, under `std140`: what OpenGL, WebGL
    /// and Vulkan (in the SPIR-V's `Offset` decorations) use, and what the
    /// HLSL says of each member with a `packoffset`.
    offset: u32,
    /// What the shader says the field holds until the program says otherwise
    /// - `float strength = 0.5;` - one float per component, or null when it
    /// says nothing. Only numbers are written there, so this is all of it.
    default: ?[]const f32 = null,
    about: About = .{},
};

pub const Block = struct {
    /// What to name in `PipelineDesc.uniform_blocks`, and what the `cbuffer`
    /// is called.
    name: []const u8,
    slot: u32,
    /// What to make the buffer, in bytes. Already a multiple of sixteen.
    size: u32,
    fields: []const Field,
    about: About = .{},

    /// Where one field starts, or null if there is no field by that name.
    pub fn offsetOf(self: Block, name: []const u8) ?u32 {
        for (self.fields) |field| {
            if (std.mem.eql(u8, field.name, name)) return field.offset;
        }
        return null;
    }
};

pub const Texture = struct {
    /// What to name in `PipelineDesc.textures`, and what the `Texture2D` is
    /// called.
    name: []const u8,
    slot: u32,
    /// A `texture2d_shadow`: read by comparing, so what is bound there is a
    /// depth texture with a sampler that compares.
    shadow: bool = false,
    /// A `texture3d`: what is bound there is a volume.
    volume: bool = false,
    /// A `texture2d_array`: what is bound there has layers.
    layered: bool = false,
    /// The table's: `texture2d pictures[];`, binding 1 of `bindless_set`,
    /// or `sampler samplers[];`, binding 0, indexed by the shader.
    bindless: bool = false,
    /// `sampler samplers[];`: the table's samplers, not a texture.
    sampler: bool = false,
    about: About = .{},
};

/// A storage buffer: an array of a type's values or of a struct's, as long
/// as what is bound there.
pub const Buffer = struct {
    name: []const u8,
    /// Its storage slot, 0 to 7.
    slot: u32,
    /// False for a `readonly buffer`, which is bound as storage too.
    writable: bool,
    /// Always false: the table holds textures and samplers.
    bindless: bool = false,
    /// The element's type, or null for a struct.
    ty: ?ast.Type,
    /// Bytes from one element to the next, under `std430`.
    stride: u32,
    /// The struct's name and fields, offsets under `std430`; empty for a type.
    struct_name: []const u8 = "",
    fields: []const Field = &.{},
    about: About = .{},
};

/// A writable image.
pub const Image = struct {
    name: []const u8,
    slot: u32,
    ty: ast.Type,
    format: ast.ImageFormat,
    about: About = .{},
};

/// What rays are followed through: a top level acceleration structure.
pub const Raytree = struct {
    name: []const u8,
    /// Nought: there is one.
    slot: u32,
    about: About = .{},
};

/// What a mesh stage writes at most, and of what.
pub const Mesh = struct {
    vertices: u32 = 0,
    primitives: u32 = 0,
    topology: enum { triangles, lines } = .triangles,
};

arena: std.heap.ArenaAllocator,
/// The C core's module, which every slice here points into but the ones
/// made on demand. Given back by `deinit`.
handle: ?*const c.fx_shader_module = null,
/// GLSL 3.30 core, for desktop OpenGL. Empty when `target.Id.glsl_330` was
/// not asked for.
glsl: Sources,
/// GLSL ES 3.00, for WebGL 2. The same text as `glsl` under a different
/// first few lines - see `glsl.Dialect`.
glsl_es: Sources,
/// HLSL for shader model 5.0, for Direct3D 11. For Direct3D 12, HLSL 6.6
/// and its DXIL are `output(.hlsl_66)` and `output(.dxil)`.
hlsl: Sources,
/// SPIR-V for Vulkan, one module per stage. Empty when
/// `target.Id.spirv_vulkan` was not asked for.
spirv: Words,
/// What every target of the table wrote, at the position of its id. Read it
/// with `output`.
outputs: []const Output,
/// Where the SPIR-V target put uniform blocks and textures, so that a
/// pipeline layout can be made from the same numbers the shader was written
/// with. See `target.BindingLayout`.
binding: target.BindingLayout = .{},
/// Its fragment stage gives no colour: `Options.depth_only`.
depth_only: bool = false,
/// In the order they were declared, which is not the order of their
/// locations.
attributes: []const Attribute,
blocks: []const Block,
textures: []const Texture,
buffers: []const Buffer = &.{},
images: []const Image = &.{},
raytrees: []const Raytree = &.{},
/// Whether it follows rays, which a device has to have for the shader to be
/// made: Direct3D 12's inline raytracing (tier 1.1), Vulkan's
/// `VK_KHR_ray_query`.
uses_rays: bool = false,
/// The stages the source has, a bit per `target.Stage`.
stage_bits: u8 = 0,
/// How many threads a group of each compute, task or mesh stage is, by
/// stage; zero for a vertex or a fragment stage.
groups: [target.stage_count][3]u32 = @splat(.{ 0, 0, 0 }),
mesh: Mesh = .{},
/// Group-shared memory, and what a task stage hands its mesh stage.
shared_bytes: u32 = 0,
payload_bytes: u32 = 0,
/// As the SPIR-V says: 0x00010000, or 0x00010500 for anything newer.
spirv_version: u32 = 0x00010000,
/// Which colours the fragment stage writes: bit `n` for `target` (0) and
/// `target1` to `target7`; none for one compiled depth only.
colours: u8 = 0,
/// What is said of each stage, by `target.Stage`; empty for one the source
/// has not.
about_stages: [target.stage_count]About = @splat(.{}),
/// With `Options.describe`: every function, in the order of the source.
functions: []const Function = &.{},
/// Worked out on demand by `uniformBlockNames` and `textureNames`, and kept
/// so that asking twice costs once.
block_names: ?[]const [:0]const u8 = null,
texture_names: ?[]const [:0]const u8 = null,

pub fn deinit(self: *Module) void {
    c.fx_shader_free(self.handle);
    self.arena.deinit();
    self.* = undefined;
}

/// What the target with this id wrote, or `.none` if it was not asked for.
///
/// ```zig
/// const vertex_words = module.output(.spirv_vulkan).words.vertex;
/// ```
pub fn output(self: *const Module, id: target.Id) Output {
    const index = @backingInt(id);
    if (index >= self.outputs.len) return .none;
    return self.outputs[index];
}

/// Whether the source has this stage.
pub fn has(self: *const Module, stage: target.Stage) bool {
    return self.stage_bits & (@as(u8, 1) << @intCast(@backingInt(stage))) != 0;
}

/// The buffer called `name`, or null.
pub fn buffer(self: *const Module, name: []const u8) ?Buffer {
    for (self.buffers) |b| {
        if (std.mem.eql(u8, b.name, name)) return b;
    }
    return null;
}

/// The block bound to `slot`, or null.
pub fn blockAt(self: *const Module, slot: u32) ?Block {
    for (self.blocks) |b| {
        if (b.slot == slot) return b;
    }
    return null;
}

/// The block called `name`, or null.
pub fn block(self: *const Module, name: []const u8) ?Block {
    for (self.blocks) |b| {
        if (std.mem.eql(u8, b.name, name)) return b;
    }
    return null;
}

/// The uniform block names in slot order, which is the list
/// `PipelineDesc.uniform_blocks` is: slot `n` is entry `n`. Built into the
/// module's own memory the first time it is asked for, so the caller frees
/// nothing.
///
/// Null when the slots have a hole in them - a shader that binds 0 and 2 has
/// no positional list, and saying so is better than handing back an entry
/// that names nothing.
pub fn uniformBlockNames(self: *Module) std.mem.Allocator.Error!?[]const [:0]const u8 {
    if (self.block_names) |names| return names;
    const names = (try self.bySlot(self.blocks.len, blockSlot, blockName)) orelse return null;
    self.block_names = names;
    return names;
}

/// The texture names in slot order, for `PipelineDesc.textures`.
pub fn textureNames(self: *Module) std.mem.Allocator.Error!?[]const [:0]const u8 {
    if (self.texture_names) |names| return names;
    const names = (try self.bySlot(self.textures.len, textureSlot, textureName)) orelse return null;
    self.texture_names = names;
    return names;
}

fn blockSlot(self: *const Module, index: usize) u32 {
    return self.blocks[index].slot;
}

fn blockName(self: *const Module, index: usize) []const u8 {
    return self.blocks[index].name;
}

fn textureSlot(self: *const Module, index: usize) u32 {
    return self.textures[index].slot;
}

fn textureName(self: *const Module, index: usize) []const u8 {
    return self.textures[index].name;
}

fn bySlot(
    self: *Module,
    count: usize,
    comptime slotOf: fn (*const Module, usize) u32,
    comptime nameOf: fn (*const Module, usize) []const u8,
) std.mem.Allocator.Error!?[]const [:0]const u8 {
    const gpa = self.arena.allocator();
    const names = try gpa.alloc([:0]const u8, count);
    var filled = try gpa.alloc(bool, count);
    @memset(filled, false);

    for (0..count) |index| {
        const slot = slotOf(self, index);
        if (slot >= count or filled[slot]) return null;
        names[slot] = try gpa.dupeSentinel(u8, nameOf(self, index), 0);
        filled[slot] = true;
    }
    return names;
}

// -------------------------------------------------------------------------
// Tests
// -------------------------------------------------------------------------

const testing = std.testing;

test "a block says where each of its fields starts" {
    const fields = [_]Field{
        .{ .name = "projection", .ty = .mat4, .offset = 0 },
        .{ .name = "tint", .ty = .vec4, .offset = 64 },
        .{ .name = "time", .ty = .float, .offset = 80 },
    };
    const b: Block = .{ .name = "Frame", .slot = 0, .size = 96, .fields = &fields };

    try testing.expectEqual(@as(?u32, 0), b.offsetOf("projection"));
    try testing.expectEqual(@as(?u32, 80), b.offsetOf("time"));
    try testing.expectEqual(@as(?u32, null), b.offsetOf("nothing"));
}
