// SPDX-License-Identifier: MIT OR Apache-2.0

//! The language's types and builtins, as Zig sees them: the same numbers the
//! C core (`Code/ShaderCompiler/fluxion_shader.h`) uses, with what a program
//! asks of a type - its spellings, its shape, its layout in a block.
const std = @import("std");

/// Every type the language has.
///
/// Deliberately short. Whole numbers - `int`, `uint` and their vectors -
/// are for counters, indices, texel coordinates and bits; they never cross
/// from one stage to the next but as an `int`, because an integer varying is
/// one more thing every target spells differently. There are no user
/// structs: each is a place where `std140` and Direct3D's constant buffer
/// packing stop agreeing, and a library that emitted both from one
/// description would be promising something it could not keep. An array is
/// a field of a uniform block and nothing else - `vec4 lights[16];` - read
/// an element at a time, every element on a register of its own, where the
/// two agree. See the README.
pub const Type = enum {
    void,
    bool,
    int,
    float,
    vec2,
    vec3,
    vec4,
    mat2,
    mat3,
    mat4,
    /// A whole number that is never negative, and its bits.
    uint,
    ivec2,
    ivec3,
    ivec4,
    uvec2,
    uvec3,
    uvec4,
    texture2d,
    /// A depth picture read by comparing with it: a shadow map.
    texture2d_shadow,
    /// A volume: slices of a picture, read at a place inside it with
    /// `sample` and `sample_level` - fog in the air, a colour grade, noise.
    texture3d,
    /// Layers of a picture, all of one size, read at a place on a picture and
    /// which layer: `vec3(uv, layer)`, between layers never.
    texture2d_array,
    /// Six square pictures, the faces of a cube, read by a direction from
    /// its middle: a sky, a reflection, a light all round.
    texture_cube,
    /// A picture a compute, task or mesh stage writes, texel by texel, and
    /// reads back: `image2d rgba16f output : 0;`. Only HLSL 6.6, DXIL and
    /// SPIR-V say it, and HLSL 5.0 in a compute stage.
    image2d,
    image3d,
    image2d_array,
    /// The table's samplers, `sampler samplers[];`, which a texture of the
    /// table is sampled with: `sample(texture2d(pictures[i], samplers[j]), uv)`.
    sampler,
    /// The triangles rays are followed through, `raytree world : 0;`: what a
    /// program builds of its geometry, a top level acceleration structure.
    raytree,
    /// A ray being followed, a local of a compute or a fragment stage or of a
    /// function they call, which only the `ray_` and `candidate_` functions
    /// take. Only HLSL 6.6, DXIL and SPIR-V say it.
    ray_query,

    pub fn fromName(name: []const u8) ?Type {
        return std.meta.stringToEnum(Type, name);
    }

    pub fn glsl(self: Type) []const u8 {
        return switch (self) {
            .void => "void",
            .bool => "bool",
            .int => "int",
            .float => "float",
            .vec2 => "vec2",
            .vec3 => "vec3",
            .vec4 => "vec4",
            .mat2 => "mat2",
            .mat3 => "mat3",
            .mat4 => "mat4",
            .uint => "uint",
            .ivec2 => "ivec2",
            .ivec3 => "ivec3",
            .ivec4 => "ivec4",
            .uvec2 => "uvec2",
            .uvec3 => "uvec3",
            .uvec4 => "uvec4",
            .texture2d => "sampler2D",
            .texture2d_shadow => "sampler2DShadow",
            .texture3d => "sampler3D",
            .texture2d_array => "sampler2DArray",
            .texture_cube => "samplerCube",
            .image2d => "image2D",
            .image3d => "image3D",
            .image2d_array => "image2DArray",
            .sampler => "sampler",
            .raytree => "raytree",
            .ray_query => "ray_query",
        };
    }

    pub fn hlsl(self: Type) []const u8 {
        return switch (self) {
            .void => "void",
            .bool => "bool",
            .int => "int",
            .float => "float",
            .vec2 => "float2",
            .vec3 => "float3",
            .vec4 => "float4",
            .mat2 => "float2x2",
            .mat3 => "float3x3",
            .mat4 => "float4x4",
            .uint => "uint",
            .ivec2 => "int2",
            .ivec3 => "int3",
            .ivec4 => "int4",
            .uvec2 => "uint2",
            .uvec3 => "uint3",
            .uvec4 => "uint4",
            .texture2d, .texture2d_shadow => "Texture2D",
            .texture3d => "Texture3D",
            .texture2d_array => "Texture2DArray",
            .texture_cube => "TextureCube",
            .image2d => "RWTexture2D",
            .image3d => "RWTexture3D",
            .image2d_array => "RWTexture2DArray",
            .sampler => "SamplerState",
            .raytree => "RaytracingAccelerationStructure",
            .ray_query => "RayQuery<RAY_FLAG_NONE>",
        };
    }

    pub fn isScalar(self: Type) bool {
        return switch (self) {
            .bool, .int, .uint, .float => true,
            else => false,
        };
    }

    /// A vector of whole numbers: `ivec2` to `uvec4`.
    pub fn isIntegerVector(self: Type) bool {
        return switch (self) {
            .ivec2, .ivec3, .ivec4, .uvec2, .uvec3, .uvec4 => true,
            else => false,
        };
    }

    /// A whole number or a vector of them.
    pub fn isInteger(self: Type) bool {
        return self == .int or self == .uint or self.isIntegerVector();
    }

    /// A vector of anything: floats or whole numbers.
    pub fn isAnyVector(self: Type) bool {
        return self.isVector() or self.isIntegerVector();
    }

    /// The scalar a value of this type is made of: `float` for a vector or a
    /// matrix of floats, `int` or `uint` for a vector of whole numbers, and
    /// a scalar is its own.
    pub fn scalar(self: Type) Type {
        return switch (self) {
            .vec2, .vec3, .vec4, .mat2, .mat3, .mat4 => .float,
            .ivec2, .ivec3, .ivec4 => .int,
            .uvec2, .uvec3, .uvec4 => .uint,
            else => self,
        };
    }

    /// The vector of `width` of `base` - a scalar for one - or null where
    /// there is none: of bools.
    pub fn vectorOf(base: Type, width: u32) ?Type {
        return switch (base) {
            .float => vector(width),
            .int => switch (width) {
                1 => .int,
                2 => .ivec2,
                3 => .ivec3,
                4 => .ivec4,
                else => null,
            },
            .uint => switch (width) {
                1 => .uint,
                2 => .uvec2,
                3 => .uvec3,
                4 => .uvec4,
                else => null,
            },
            else => null,
        };
    }

    /// Any kind of texture: a name for one, never a value.
    pub fn isTexture(self: Type) bool {
        return self == .texture2d or self == .texture2d_shadow or self == .texture3d or self == .texture2d_array or self == .texture_cube;
    }

    /// What a texture is read at: a place on a picture, in a volume, on one of
    /// a picture's layers, or a direction from a cube's middle.
    pub fn isImage(self: Type) bool {
        return self == .image2d or self == .image3d or self == .image2d_array;
    }

    pub fn coordinate(self: Type) Type {
        return if (self == .texture3d or self == .texture2d_array or self == .texture_cube) .vec3 else .vec2;
    }

    pub fn isVector(self: Type) bool {
        return switch (self) {
            .vec2, .vec3, .vec4 => true,
            else => false,
        };
    }

    pub fn isMatrix(self: Type) bool {
        return switch (self) {
            .mat2, .mat3, .mat4 => true,
            else => false,
        };
    }

    /// True where arithmetic makes sense: everything but `void`, `bool` and a
    /// texture.
    pub fn isNumeric(self: Type) bool {
        return switch (self) {
            .int, .float, .vec2, .vec3, .vec4, .mat2, .mat3, .mat4 => true,
            else => self.isInteger(),
        };
    }

    /// How many components wide, for a scalar or a vector.
    pub fn components(self: Type) u32 {
        return switch (self) {
            .bool, .int, .uint, .float => 1,
            .vec2, .ivec2, .uvec2 => 2,
            .vec3, .ivec3, .uvec3 => 3,
            .vec4, .ivec4, .uvec4 => 4,
            else => 0,
        };
    }

    /// How many rows and columns, for a matrix.
    pub fn dimension(self: Type) u32 {
        return switch (self) {
            .mat2 => 2,
            .mat3 => 3,
            .mat4 => 4,
            else => 0,
        };
    }

    /// The vector of that width: 2 is `vec2`, and 1 is `float`.
    pub fn vector(width: u32) ?Type {
        return switch (width) {
            1 => .float,
            2 => .vec2,
            3 => .vec3,
            4 => .vec4,
            else => null,
        };
    }

    pub fn matrix(size: u32) ?Type {
        return switch (size) {
            2 => .mat2,
            3 => .mat3,
            4 => .mat4,
            else => null,
        };
    }

    /// Bytes this occupies in a uniform block, under `std140`. See
    /// `alignmentInBlock`.
    pub fn sizeInBlock(self: Type) u32 {
        return switch (self) {
            .bool, .int, .uint, .float => 4,
            .vec2, .ivec2, .uvec2 => 8,
            .vec3, .ivec3, .uvec3 => 12,
            .vec4, .ivec4, .uvec4 => 16,
            // A matrix is its columns, each one padded to sixteen bytes.
            .mat2 => 32,
            .mat3 => 48,
            .mat4 => 64,
            else => 0,
        };
    }

    /// Bytes from one element of an array of this type to the next, in a
    /// uniform block: a register at least, as `std140` and a constant buffer
    /// both start every element on one.
    pub fn strideInArray(self: Type) u32 {
        return std.mem.alignForward(u32, self.sizeInBlock(), 16);
    }

    /// What a field of this type has to start on.
    ///
    /// `std140` rounds a `vec3` up to sixteen, a `vec2` to eight, and a matrix
    /// to a register per column.
    ///
    /// Direct3D's constant buffer does not say the same for every member: it
    /// packs into four-float registers, starting a value at the next four
    /// bytes where it will not straddle one, so a `vec2` or `vec3` after a
    /// single scalar starts at 4, and a small value after a `mat2` or a
    /// `mat3` goes into the free part of the matrix's last register. The two
    /// agree wherever a member starts a register anyway; see the README's
    /// account of the block layout.
    pub fn alignmentInBlock(self: Type) u32 {
        return switch (self) {
            .bool, .int, .uint, .float => 4,
            .vec2, .ivec2, .uvec2 => 8,
            .vec3, .vec4, .mat2, .mat3, .mat4, .ivec3, .ivec4, .uvec3, .uvec4 => 16,
            else => 1,
        };
    }
};

/// The functions the language brings with it.
///
/// Each one exists in both languages; the ones that are spelled differently,
/// or mean something different under the same spelling, are the reason this
/// is a list rather than "whatever the driver has". See `glsl` and `hlsl`.
pub const Builtin = enum {
    // Reading a texture.
    sample,
    sample_level,
    sample_bias,
    sample_compare,
    /// One texel, by where it is in whole numbers and which level: no
    /// filter, no edge rule, what is there.
    texel_fetch,
    /// How many texels across a level is, in whole numbers.
    texture_size,
    // One argument, componentwise.
    abs,
    floor,
    ceil,
    fract,
    sqrt,
    inversesqrt,
    sin,
    cos,
    tan,
    asin,
    acos,
    atan,
    exp,
    log,
    exp2,
    log2,
    sign,
    normalize,
    saturate,
    ddx,
    ddy,
    // Two arguments, componentwise.
    min,
    max,
    pow,
    mod,
    step,
    atan2,
    reflect,
    // Three arguments, componentwise.
    clamp,
    mix,
    smoothstep,
    // Reductions.
    length,
    distance,
    dot,
    cross,
    // Matrices.
    transpose,
    /// How many elements a buffer holds: a uint.
    buffer_length,
    /// How many texels across an image is: an ivec2, or an ivec3 for a
    /// volume or layers.
    image_size,
    // An element of a buffer, of shared memory or a texel of an image,
    // changed by one thread at a time: each gives back what was there.
    atomic_add,
    atomic_min,
    atomic_max,
    atomic_and,
    atomic_or,
    atomic_xor,
    atomic_exchange,
    atomic_compare_exchange,
    // Every thread of the group waits here, and sees what the others wrote.
    group_barrier,
    device_barrier,
    all_barrier,
    // A mesh stage's counts, and a task stage's groups of mesh stages.
    set_mesh_outputs,
    dispatch_mesh,
    // The threads of a wave, the lanes of one instruction.
    wave_lane_count,
    wave_lane_index,
    wave_is_first_lane,
    wave_any,
    wave_all,
    wave_ballot,
    wave_count_bits,
    wave_prefix_count_bits,
    wave_read_first,
    wave_read_lane,
    wave_sum,
    wave_product,
    wave_min,
    wave_max,
    wave_and,
    wave_or,
    wave_xor,
    wave_prefix_sum,
    wave_prefix_product,
    ray_begin,
    ray_next,
    ray_accept,
    ray_met,
    ray_distance,
    ray_instance,
    ray_geometry,
    ray_triangle,
    ray_corners,
    ray_front,
    candidate_distance,
    candidate_instance,
    candidate_geometry,
    candidate_triangle,
    candidate_corners,
    candidate_front,

    pub fn fromName(name: []const u8) ?Builtin {
        return std.meta.stringToEnum(Builtin, name);
    }
};

/// What a writable image holds, as the source names it after `image2d`:
/// the C core's `fx_shader_image_format`, in its order.
pub const ImageFormat = enum {
    rgba32f,
    rgba16f,
    rgba8,
    rgba8_snorm,
    rg32f,
    rg16f,
    r32f,
    r16f,
    r11g11b10f,
    rgb10a2,
    rgba32ui,
    rg32ui,
    r32ui,
    rgba32i,
    r32i,

    pub fn fromName(name: []const u8) ?ImageFormat {
        return std.meta.stringToEnum(ImageFormat, name);
    }
};
// -------------------------------------------------------------------------
// Tests
// -------------------------------------------------------------------------

const testing = std.testing;

test "a type knows what each language calls it" {
    try testing.expectEqualStrings("vec4", Type.vec4.glsl());
    try testing.expectEqualStrings("float4", Type.vec4.hlsl());
    try testing.expectEqualStrings("mat3", Type.mat3.glsl());
    try testing.expectEqualStrings("float3x3", Type.mat3.hlsl());
    try testing.expectEqualStrings("sampler2D", Type.texture2d.glsl());
    try testing.expectEqualStrings("Texture2D", Type.texture2d.hlsl());
    try testing.expectEqualStrings("sampler2DShadow", Type.texture2d_shadow.glsl());
    try testing.expectEqualStrings("Texture2D", Type.texture2d_shadow.hlsl());
}

test "a type is one shape or another" {
    try testing.expect(Type.float.isScalar());
    try testing.expect(Type.vec3.isVector());
    try testing.expect(Type.mat4.isMatrix());
    try testing.expect(!Type.texture2d.isNumeric());
    try testing.expect(!Type.texture2d_shadow.isNumeric());
    try testing.expect(Type.texture2d_shadow.isTexture());
    try testing.expect(!Type.vec4.isTexture());
    try testing.expect(!Type.bool.isNumeric());
    try testing.expectEqual(@as(u32, 3), Type.vec3.components());
    try testing.expectEqual(@as(u32, 4), Type.mat4.dimension());
    try testing.expectEqual(Type.vec2, Type.vector(2).?);
    try testing.expectEqual(Type.float, Type.vector(1).?);
    try testing.expectEqual(@as(?Type, null), Type.vector(5));
}

test "the block layout is the one both APIs agree on" {
    // A vec3 is twelve bytes but starts on sixteen, which is what std140 says
    // and what a constant buffer register forces.
    try testing.expectEqual(@as(u32, 12), Type.vec3.sizeInBlock());
    try testing.expectEqual(@as(u32, 16), Type.vec3.alignmentInBlock());
    // A float packs into the space after it rather than starting a register.
    try testing.expectEqual(@as(u32, 4), Type.float.alignmentInBlock());
    // A mat4 is four columns of four floats.
    try testing.expectEqual(@as(u32, 64), Type.mat4.sizeInBlock());
    try testing.expectEqual(@as(u32, 48), Type.mat3.sizeInBlock());
}

test "a name is a type only when the language has one by that name" {
    try testing.expectEqual(Type.vec2, Type.fromName("vec2").?);
    try testing.expectEqual(@as(?Type, null), Type.fromName("vec5"));
    try testing.expectEqual(@as(?Type, null), Type.fromName("projection"));
}

test "the builtins are found by the name they are called by" {
    try testing.expectEqual(Builtin.smoothstep, Builtin.fromName("smoothstep").?);
    try testing.expectEqual(@as(?Builtin, null), Builtin.fromName("texture"));
}
