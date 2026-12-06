// SPDX-License-Identifier: BSL-1.0

//! The outputs, by number: which ones `compileWith` writes, and how SPIR-V
//! numbers what it binds. The numbers are the C core's `fx_shader_target`.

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
pub const BindingLayout = struct {
    uniform_set: u32 = 0,
    texture_set: u32 = 1,
};

/// One output, by its number.
pub const Id = enum(u8) {
    /// Desktop OpenGL 3.3: `Module.glsl`.
    glsl_330 = 0,
    /// WebGL 2, OpenGL ES 3.0: `Module.glsl_es`.
    glsl_es_300 = 1,
    /// Direct3D 11, and the source the Direct3D 12 toolchain compiles:
    /// `Module.hlsl`.
    hlsl_50 = 2,
    /// Vulkan 1.0, as SPIR-V 1.0: one module per stage, in
    /// `Module.output(.spirv_vulkan).words`.
    spirv_vulkan = 3,
    _,
};

/// How many outputs there are.
pub const count = 4;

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
    /// Which targets to write. The default is every one: the three text
    /// languages and SPIR-V. Ask for the one the backend runs, and only it
    /// is written.
    targets: Set = .every,
    /// Where SPIR-V puts uniform blocks and textures.
    binding: BindingLayout = .{},
    /// SPIR-V: write `OpName` for every variable, function and member, so a
    /// disassembly reads like the source. Off by default, because a name is
    /// bytes a driver reads past.
    debug_names: bool = false,
    /// The fragment stage gives no colour: what a pass with no colour
    /// attachment draws with - a shadow map, a depth prepass. It writes no
    /// `target`, and none is declared for it in any language; the stage
    /// still runs, to `discard` what it leaves out.
    depth_only: bool = false,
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
}
