// SPDX-License-Identifier: MIT OR Apache-2.0

//! The outputs, by number: which ones `compileWith` writes, and how SPIR-V
//! and HLSL number what they bind. The numbers are the C core's
//! `fx_shader_target` and `fx_shader_stage`.

const std = @import("std");

/// Where each kind of resource goes, for the targets that number them in
/// spaces: SPIR-V's descriptor sets, and a Direct3D register space later.
///
/// **The binding of a resource is a pure function of its kind and its slot**:
/// a uniform block at slot `n` is binding `n` of `uniform_set`, and a texture
/// at slot `n` is binding `n` of `texture_set`. Nothing is added, nothing is
/// a magic base. That is the same contract the RHI has - two slot spaces,
/// `setUniformBuffer(slot)` and `setTexture(slot)` - so a pipeline layout is
/// two sets, and the shader, the layout and the calls agree by construction.
///
/// A buffer at slot `n`, readonly or writable, is binding `n` of
/// `storage_set` (`n` is 0 to 7), and an image at slot `n` binding `8 + n`
/// of it. The table - `texture2d pictures[];` and `sampler samplers[];` -
/// is `bindless_set`: its samplers binding 0, its textures binding 1. A
/// raytree at slot `n` is binding `12 + n` of `storage_set`. In HLSL a buffer
/// is `u<n>`, an image `u<8+n>`, the table `t0` and `s0` of space 1, and a
/// raytree `t<n>` of space 2; all else is in space 0.
pub const BindingLayout = struct {
    uniform_set: u32 = 0,
    texture_set: u32 = 1,
    storage_set: u32 = 2,
    bindless_set: u32 = 3,
};

/// A stage, by number.
pub const Stage = enum(u8) {
    vertex = 0,
    fragment = 1,
    compute = 2,
    /// Direct3D's amplification stage: groups of mesh stages, decided on
    /// the GPU.
    task = 3,
    mesh = 4,
};

/// How many stages there are.
pub const stage_count = 5;

/// One output, by its number.
pub const Id = enum(u8) {
    /// Desktop OpenGL 3.3: `Module.glsl`.
    glsl_330 = 0,
    /// WebGL 2, OpenGL ES 3.0: `Module.glsl_es`.
    glsl_es_300 = 1,
    /// Direct3D 11, and the source the Direct3D 12 toolchain compiles:
    /// `Module.hlsl`.
    hlsl_50 = 2,
    /// Vulkan, as SPIR-V 1.0 - or 1.5 for a shader with a compute, task or
    /// mesh stage, a buffer, an image, shared memory, an atomic, a barrier, a
    /// wave operation, a table or a ray query: one module per stage, in
    /// `Module.output(.spirv_vulkan).words`.
    spirv_vulkan = 3,
    /// Direct3D 12, as HLSL for shader model 6.6: the text DXC compiles.
    hlsl_66 = 4,
    /// Direct3D 12: the HLSL 6.6 compiled for shader model 6.5 - nothing in
    /// it needs more, and Windows 10's Direct3D 12 runs no newer - and
    /// signed by Microsoft's DXC, on Windows, in `Module.output(.dxil).bytes`.
    dxil = 5,
    _,
};

/// How many outputs there are.
pub const count = 6;

/// Which outputs to write, as a set of ids.
pub const Set = struct {
    bits: u64 = 0,

    /// The most ids a set can hold.
    pub const capacity = 64;

    /// The three text targets.
    pub const text_targets: Set = .of(&.{ .glsl_330, .glsl_es_300, .hlsl_50 });
    /// Every target this library ships: what `compile` writes, and what a
    /// program hands Fluxion RHI so that one shader runs on every backend.
    pub const every: Set = text_targets.with(.spirv_vulkan);
    /// What a shader with anything newer than a vertex and a fragment stage
    /// is written as: HLSL 6.6 and SPIR-V 1.5. Add `.dxil` for DXC's.
    pub const modern: Set = .of(&.{ .hlsl_66, .spirv_vulkan });

    pub fn of(ids: []const Id) Set {
        var set: Set = .{};
        for (ids) |id| set = set.with(id);
        return set;
    }

    pub fn with(self: Set, id: Id) Set {
        std.debug.assert(@backingInt(id) < capacity);
        return .{ .bits = self.bits | (@as(u64, 1) << @intCast(@backingInt(id))) };
    }

    pub fn contains(self: Set, id: Id) bool {
        if (@backingInt(id) >= capacity) return false;
        return self.bits & (@as(u64, 1) << @intCast(@backingInt(id))) != 0;
    }
};

/// What `compileWith` is asked for.
pub const Options = struct {
    /// Which targets to write. The default is the four every shader of a
    /// vertex and a fragment stage has: the three text languages and SPIR-V.
    /// Ask for the one the backend runs, and only it is written; a target
    /// that cannot say the shader fails the compile, saying why.
    targets: Set = .every,
    /// Where SPIR-V and HLSL 6.6 put what they bind.
    binding: BindingLayout = .{},
    /// DXIL: the folder `dxcompiler.dll` and `dxil.dll` are in; null for
    /// the one the program is in, then wherever Windows looks.
    dxc_directory: ?[:0]const u8 = null,
    /// SPIR-V: write `OpName` for every variable, function and member, so a
    /// disassembly reads like the source. Off by default, because a name is
    /// bytes a driver reads past.
    debug_names: bool = false,
    /// The fragment stage gives no colour: what a pass with no colour
    /// attachment draws with - a shadow map, a depth prepass. It writes no
    /// `target`, and none is declared for it in any language; the stage
    /// still runs, to `discard` what it leaves out.
    depth_only: bool = false,
    /// For a program that shows the shader to somebody: the module says where
    /// each declaration is and what the comment above it says, and lists the
    /// functions. Off, those are empty and cost nothing.
    describe: bool = false,
    /// The source is functions for other shaders to take in, and what they
    /// need: no stage is asked for, and nothing is wrong with what is declared
    /// and never used.
    library: bool = false,
};

const testing = std.testing;

test "a set holds ids" {
    const set: Set = .of(&.{ .glsl_330, .spirv_vulkan });
    try testing.expect(set.contains(.glsl_330));
    try testing.expect(!set.contains(.hlsl_50));
    try testing.expect(set.contains(.spirv_vulkan));
    try testing.expect(!set.contains(@fromBackingInt(200)));
    try testing.expect(Set.text_targets.contains(.glsl_es_300));
    try testing.expect(!Set.text_targets.contains(.spirv_vulkan));
    try testing.expect(Set.modern.contains(.hlsl_66));
    try testing.expect(!Set.modern.contains(.glsl_330));
}
