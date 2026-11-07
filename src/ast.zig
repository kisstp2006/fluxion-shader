// SPDX-License-Identifier: BSL-1.0

//! The shape of a shader, as the parser leaves it and the emitters read it.
//!
//! One tree, annotated in place rather than copied: `parse` fills in the
//! shape, `sema` fills in `Expr.ty` and every `binding` and `target`, and the
//! two emitters read both. A second tree would mean two things to keep in
//! step, and the annotations are exactly what tells `a * b` on two matrices
//! from `a * b` on two floats - which is the difference between `*` and
//! `mul` on the way out.
//!
//! Every node carries the byte offset it began at, and nothing else about
//! where it is. A line and a column come from `fluxion-text`'s
//! `Parser.locationAt` when there is something to report.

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

/// What a name turned out to mean. Filled in by `sema`; the emitters read it
/// to decide whether a name is written as itself, as a field of the stage's
/// input struct, or as something the API spells differently.
pub const Binding = union(enum) {
    /// Declared in this block, or a parameter of the function around it.
    local,
    attribute: u32,
    varying: u32,
    uniform_field: struct { block: u32, field: u32 },
    texture: u32,
    constant: u32,
    /// A `private` value of this stage's.
    private: u32,
    /// `position`: the clip-space vertex output.
    position,
    /// `target`: the fragment colour output.
    target,
    /// `vertex_index` and `instance_index`.
    vertex_index,
    instance_index,
    /// `frag_depth`: the fragment's depth, written over the one the
    /// rasterizer gave it, which is what it holds until it is.
    frag_depth,
    /// `frag_coord`: where the fragment is on what is drawn into, in pixels,
    /// its centre on a half; read only.
    frag_coord,
    /// `front_facing`: whether the triangle shows its front; read only.
    front_facing,
};

/// What a call turned out to be.
pub const CallTarget = union(enum) {
    unresolved,
    builtin: Builtin,
    /// `vec4(x, y, z, w)` and the rest.
    construct: Type,
    /// An index into `Program.functions`.
    user: u32,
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

    pub fn fromName(name: []const u8) ?Builtin {
        return std.meta.stringToEnum(Builtin, name);
    }
};

pub const UnaryOp = enum { negate, not, bit_not };

pub const BinaryOp = enum {
    add,
    subtract,
    multiply,
    divide,
    remainder,
    less,
    less_equal,
    greater,
    greater_equal,
    equal,
    not_equal,
    logical_and,
    logical_or,
    bit_and,
    bit_or,
    bit_xor,
    shift_left,
    shift_right,

    /// `&`, `|`, `^`, `<<` and `>>`: what works on the bits of whole numbers.
    pub fn isBitwise(self: BinaryOp) bool {
        return switch (self) {
            .bit_and, .bit_or, .bit_xor, .shift_left, .shift_right => true,
            else => false,
        };
    }

    pub fn isShift(self: BinaryOp) bool {
        return self == .shift_left or self == .shift_right;
    }

    pub fn isComparison(self: BinaryOp) bool {
        return switch (self) {
            .less, .less_equal, .greater, .greater_equal, .equal, .not_equal => true,
            else => false,
        };
    }

    pub fn isLogical(self: BinaryOp) bool {
        return self == .logical_and or self == .logical_or;
    }

    pub fn spelling(self: BinaryOp) []const u8 {
        return switch (self) {
            .add => "+",
            .subtract => "-",
            .multiply => "*",
            .divide => "/",
            .remainder => "%",
            .less => "<",
            .less_equal => "<=",
            .greater => ">",
            .greater_equal => ">=",
            .equal => "==",
            .not_equal => "!=",
            .logical_and => "&&",
            .logical_or => "||",
            .bit_and => "&",
            .bit_or => "|",
            .bit_xor => "^",
            .shift_left => "<<",
            .shift_right => ">>",
        };
    }
};

pub const AssignOp = enum {
    set,
    add,
    subtract,
    multiply,
    divide,
    bit_and,
    bit_or,
    bit_xor,
    shift_left,
    shift_right,

    /// The binary operator a compound assignment stands for, for the sake of
    /// type checking it.
    pub fn binary(self: AssignOp) ?BinaryOp {
        return switch (self) {
            .set => null,
            .add => .add,
            .subtract => .subtract,
            .multiply => .multiply,
            .divide => .divide,
            .bit_and => .bit_and,
            .bit_or => .bit_or,
            .bit_xor => .bit_xor,
            .shift_left => .shift_left,
            .shift_right => .shift_right,
        };
    }

    pub fn spelling(self: AssignOp) []const u8 {
        return switch (self) {
            .set => "=",
            .add => "+=",
            .subtract => "-=",
            .multiply => "*=",
            .divide => "/=",
            .bit_and => "&=",
            .bit_or => "|=",
            .bit_xor => "^=",
            .shift_left => "<<=",
            .shift_right => ">>=",
        };
    }
};

pub const Expr = struct {
    kind: Kind,
    /// Filled in by `sema`. `.void` until then.
    ty: Type = .void,
    offset: u32,

    pub const Kind = union(enum) {
        number: Number,
        boolean: bool,
        name: Name,
        field: Field,
        call: Call,
        /// `lights[i]`: one element of an array.
        index: Index,
        unary: Unary,
        binary: Binary,
        ternary: Ternary,
    };

    pub const Index = struct {
        /// The array: a uniform block's field, by name.
        base: *Expr,
        /// Which element, an `int`, from nought.
        index: *Expr,
    };

    pub const Number = struct {
        /// As written, so `1e-3` stays `1e-3`.
        bytes: []const u8,
        /// Written with a point or an exponent. An integer literal used where
        /// a float is wanted is emitted with a `.0` put on it, because GLSL
        /// and HLSL both accept the conversion and neither is improved by
        /// relying on it.
        is_float: bool,
        /// Written with a `u`, or a whole number written where a `uint`
        /// belongs: emitted with a `u` on it, since neither GLSL 3.30 nor
        /// GLSL ES 3.00 turns an `int` into a `uint` by itself.
        is_unsigned: bool = false,
    };

    pub const Name = struct {
        text: []const u8,
        binding: Binding = .local,
    };

    pub const Field = struct {
        base: *Expr,
        /// `xyz`, `rgba`, or one field of a uniform block reached through no
        /// base at all - see `sema`, which only ever produces swizzles here.
        name: []const u8,
    };

    pub const Call = struct {
        name: []const u8,
        args: []*Expr,
        target: CallTarget = .unresolved,
    };

    pub const Unary = struct {
        op: UnaryOp,
        operand: *Expr,
    };

    pub const Binary = struct {
        op: BinaryOp,
        lhs: *Expr,
        rhs: *Expr,
    };

    pub const Ternary = struct {
        cond: *Expr,
        then: *Expr,
        other: *Expr,
    };
};

pub const Stmt = struct {
    kind: Kind,
    offset: u32,

    pub const Kind = union(enum) {
        declare: Declare,
        assign: Assign,
        /// A call whose result is thrown away.
        expression: *Expr,
        conditional: Conditional,
        loop: Loop,
        while_loop: WhileLoop,
        ret: ?*Expr,
        discard,
        block: []Stmt,
    };

    pub const Declare = struct {
        ty: Type,
        name: []const u8,
        value: ?*Expr,
    };

    pub const Assign = struct {
        target: *Expr,
        op: AssignOp,
        value: *Expr,
    };

    pub const Conditional = struct {
        cond: *Expr,
        then: []Stmt,
        otherwise: ?[]Stmt,
    };

    pub const Loop = struct {
        /// `for (int i = 0; ...)`, always a declaration when there is one.
        init: ?Declare,
        cond: ?*Expr,
        step: ?Assign,
        body: []Stmt,
        unroll: Unroll = .auto,
    };

    pub const WhileLoop = struct {
        cond: *Expr,
        body: []Stmt,
        unroll: Unroll = .auto,
    };

    /// What a loop asks of the compiler that turns it into machine code:
    /// nothing, to be unrolled, or to stay a loop - `[[unroll]]` or
    /// `[[dont_unroll]]` before it, as GL_EXT_control_flow_attributes
    /// writes them. A loop with a large body run a few times may take a
    /// compiler that unrolls it far longer to compile than it saves.
    pub const Unroll = enum { auto, unroll, dont_unroll };
};

// -------------------------------------------------------------------------
// What a whole shader is
// -------------------------------------------------------------------------

pub const Attribute = struct {
    name: []const u8,
    ty: Type,
    location: u32,
    offset: u32,
};

pub const Varying = struct {
    name: []const u8,
    ty: Type,
    offset: u32,
};

pub const BlockField = struct {
    name: []const u8,
    /// The type of the field, or of each element of an array.
    ty: Type,
    /// How many elements, for an array - `vec4 lights[16];` - and nought for
    /// one value.
    count: u32 = 0,
    /// Bytes from the start of the block. Worked out by `sema`, under
    /// `std140`: what OpenGL, WebGL and Vulkan use, and not always what a
    /// Direct3D constant buffer does - see `Type.alignmentInBlock`.
    byte_offset: u32 = 0,
    offset: u32,
    /// What the field holds until a program says otherwise, as written:
    /// `float strength = 0.5;`. Never emitted - a block in GLSL or HLSL has
    /// nowhere to keep it - but handed back, so the program that fills the
    /// buffer can start from it.
    default: ?*Expr = null,
    /// `default` worked out by `sema`, one float per component. Empty for a
    /// field with none.
    default_values: []const f32 = &.{},

    /// Bytes the field takes: an array's elements are `Type.strideInArray`
    /// apart, and the last one takes as many as the others.
    pub fn size(self: BlockField) u32 {
        return if (self.count == 0) self.ty.sizeInBlock() else self.ty.strideInArray() * self.count;
    }
};

pub const UniformBlock = struct {
    name: []const u8,
    slot: u32,
    fields: []BlockField,
    /// Bytes the whole block takes, rounded up to sixteen.
    size: u32 = 0,
    offset: u32,
};

pub const Texture = struct {
    name: []const u8,
    /// `texture2d` or `texture2d_shadow`.
    ty: Type = .texture2d,
    slot: u32,
    offset: u32,
};

pub const Constant = struct {
    name: []const u8,
    ty: Type,
    value: *Expr,
    offset: u32,
};

/// `private vec4 coat;`: a value of one stage's run, one pixel's or one vertex's,
/// that its functions read and write. What it holds before it is written is not
/// said, and the two stages have one each, never the same.
pub const Private = struct {
    name: []const u8,
    ty: Type,
    offset: u32,
};

pub const Parameter = struct {
    name: []const u8,
    ty: Type,
    offset: u32,
};

pub const Function = struct {
    name: []const u8,
    returns: Type,
    params: []Parameter,
    body: []Stmt,
    offset: u32,
};

pub const Stage = struct {
    body: []Stmt,
    offset: u32,
};

/// Everything one source file declared.
pub const Program = struct {
    attributes: []Attribute = &.{},
    varyings: []Varying = &.{},
    blocks: []UniformBlock = &.{},
    textures: []Texture = &.{},
    constants: []Constant = &.{},
    privates: []const Private = &.{},
    functions: []Function = &.{},
    vertex: ?Stage = null,
    fragment: ?Stage = null,
    /// The fragment stage gives no colour: `Options.depth_only`.
    depth_only: bool = false,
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

test "a compound assignment knows the operator it stands for" {
    try testing.expectEqual(@as(?BinaryOp, null), AssignOp.set.binary());
    try testing.expectEqual(BinaryOp.multiply, AssignOp.multiply.binary().?);
    try testing.expectEqualStrings("+=", AssignOp.add.spelling());
}
