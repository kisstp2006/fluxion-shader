// SPDX-License-Identifier: BSL-1.0

//! What the tree means, and whether it means anything.
//!
//! Every name is resolved to the thing it names, every expression is given a
//! type, and every call is matched against what it is calling. The emitters
//! read all three: `a * b` is one operator on two floats and another on a
//! matrix and a vector, and only a type says which.
//!
//! **Errors are counted, not thrown.** A type error in one statement does not
//! stop the next one being checked, so a shader with three mistakes in it
//! reports three. An expression that went wrong takes the type `void`, and
//! everything built on `void` is left alone - one complaint per mistake,
//! rather than one per use of it.
//!
//! **A function may not touch a stage.** Parameters, locals, constants,
//! uniform fields and textures, and nothing else: no attributes, no varyings,
//! no `position`, no `target`. That is not tidiness. Every function is
//! emitted into both the vertex and the fragment source, and one that read an
//! attribute could not be.

const std = @import("std");
const Allocator = std.mem.Allocator;

const ast = @import("ast.zig");
const builtins = @import("builtins.zig");
const Diagnostics = @import("diag.zig");

pub const Error = error{CheckFailed} || Allocator.Error;

/// Which stage a body belongs to, or neither.
pub const Where = enum { vertex, fragment, function };

const Sema = @This();

arena: Allocator,
program: *ast.Program,
diagnostics: *Diagnostics,
locals: std.ArrayList(Local) = .empty,
depth: u32 = 0,
where: Where = .function,
returns: ast.Type = .void,
/// What has been reached, so that what has not can be named at the end. A
/// texture or a block the driver would strip is a binding that fails later
/// with a message about something else.
used_textures: []bool = &.{},
used_blocks: []bool = &.{},
written_varyings: []bool = &.{},
/// Whether the name being checked is the array of an element - `lights` of
/// `lights[i]` - which is the one place an array's name may stand.
indexing: bool = false,

const Local = struct {
    name: []const u8,
    ty: ast.Type,
    depth: u32,
};

/// Resolve and type-check a whole program, in place.
pub fn check(arena: Allocator, program: *ast.Program, diagnostics: *Diagnostics) Error!void {
    var self: Sema = .{ .arena = arena, .program = program, .diagnostics = diagnostics };
    try self.run();
    if (diagnostics.failed()) return error.CheckFailed;
}

fn run(self: *Sema) Error!void {
    try self.checkDeclarations();

    self.used_textures = try self.arena.alloc(bool, self.program.textures.len);
    @memset(self.used_textures, false);
    self.used_blocks = try self.arena.alloc(bool, self.program.blocks.len);
    @memset(self.used_blocks, false);
    self.written_varyings = try self.arena.alloc(bool, self.program.varyings.len);
    @memset(self.written_varyings, false);

    for (self.program.constants) |*c| {
        self.where = .function;
        self.depth = 0;
        self.locals.clearRetainingCapacity();
        const ty = try self.expression(c.value);
        _ = self.coerce(c.value, c.ty, ty, "this constant");
    }

    for (self.program.functions, 0..) |*f, index| {
        _ = index;
        self.where = .function;
        self.returns = f.returns;
        self.depth = 0;
        self.locals.clearRetainingCapacity();
        for (f.params) |param| try self.declareLocal(param.name, param.ty, param.offset);
        try self.body(f.body);
        if (f.returns != .void and !returnsEverywhere(f.body)) {
            self.diagnostics.report(f.offset, "`{s}` returns {s}, and this path reaches the end without returning one", .{
                f.name, f.returns.glsl(),
            });
        }
    }

    if (self.program.vertex) |*stage| {
        self.where = .vertex;
        self.returns = .void;
        self.depth = 0;
        self.locals.clearRetainingCapacity();
        try self.body(stage.body);
        if (!writesTo(stage.body, .position)) {
            self.diagnostics.report(stage.offset, "the vertex stage never writes `position`, so nothing would be drawn", .{});
        }
    } else {
        self.diagnostics.report(0, "there is no vertex stage; a shader needs one", .{});
    }

    if (self.program.fragment) |*stage| {
        self.where = .fragment;
        self.returns = .void;
        self.depth = 0;
        self.locals.clearRetainingCapacity();
        try self.body(stage.body);
        if (!self.program.depth_only and !writesTo(stage.body, .target)) {
            self.diagnostics.report(stage.offset, "the fragment stage never writes `target`, so it has no colour to give", .{});
        }
    } else {
        self.diagnostics.report(0, "there is no fragment stage; a shader needs one", .{});
    }

    self.reportUnused();
}

/// What was declared and never reached.
///
/// Not tidiness either: a driver removes a uniform block nothing reads and a
/// sampler nothing samples, and the binding a program then asks for by name
/// is not there. The failure lands at pipeline creation, a long way from the
/// line that caused it, so it is named here instead.
fn reportUnused(self: *Sema) void {
    for (self.program.textures, self.used_textures) |t, used| {
        if (!used) self.diagnostics.report(t.offset, "`{s}` is declared and never sampled; a driver would remove it and binding it would then fail", .{t.name});
    }
    for (self.program.blocks, self.used_blocks) |b, used| {
        if (!used) self.diagnostics.report(b.offset, "nothing reads any field of `{s}`; a driver would remove the block and binding it would then fail", .{b.name});
    }
    for (self.program.varyings, self.written_varyings) |v, written| {
        if (!written) self.diagnostics.report(v.offset, "`{s}` is never written by the vertex stage, so the fragment stage would read whatever was there", .{v.name});
    }
}

// -------------------------------------------------------------------------
// The declarations, and what they may not be called
// -------------------------------------------------------------------------

fn checkDeclarations(self: *Sema) Error!void {
    var seen: std.StringHashMapUnmanaged(u32) = .empty;
    defer seen.deinit(self.arena);

    const Slots = struct {
        fn clash(
            sema: *Sema,
            used: *std.AutoHashMapUnmanaged(u32, void),
            slot: u32,
            offset: u32,
            what: []const u8,
        ) Allocator.Error!void {
            const gop = try used.getOrPut(sema.arena, slot);
            if (gop.found_existing) {
                sema.diagnostics.report(offset, "two {s} share slot {d}", .{ what, slot });
            }
        }
    };

    var locations: std.AutoHashMapUnmanaged(u32, void) = .empty;
    defer locations.deinit(self.arena);
    var block_slots: std.AutoHashMapUnmanaged(u32, void) = .empty;
    defer block_slots.deinit(self.arena);
    var texture_slots: std.AutoHashMapUnmanaged(u32, void) = .empty;
    defer texture_slots.deinit(self.arena);

    for (self.program.attributes) |a| {
        try self.declareGlobal(&seen, a.name, a.offset);
        try Slots.clash(self, &locations, a.location, a.offset, "attributes");
        if (a.ty.isTexture() or a.ty == .bool or a.ty == .void) {
            self.diagnostics.report(a.offset, "an attribute cannot be {s}", .{a.ty.glsl()});
        }
    }
    for (self.program.varyings) |v| {
        try self.declareGlobal(&seen, v.name, v.offset);
        if (!v.ty.isNumeric() or v.ty.isMatrix()) {
            self.diagnostics.report(v.offset, "a varying is a float or a vector, not {s}", .{v.ty.glsl()});
        } else if (v.ty.isInteger() and v.ty != .int) {
            self.diagnostics.report(v.offset, "a varying of whole numbers is an `int`: a {s} would be spelled another way on every target", .{v.ty.glsl()});
        }
    }
    for (self.program.textures) |t| {
        try self.declareGlobal(&seen, t.name, t.offset);
        try Slots.clash(self, &texture_slots, t.slot, t.offset, "textures");
    }
    for (self.program.constants) |c| {
        try self.declareGlobal(&seen, c.name, c.offset);
        if (c.ty.isTexture()) self.diagnostics.report(c.offset, "a texture is not a constant", .{});
    }
    for (self.program.privates) |p| {
        try self.declareGlobal(&seen, p.name, p.offset);
        if (!p.ty.isNumeric()) self.diagnostics.report(p.offset, "a private value is a number, a vector or a matrix, and this is {s}", .{p.ty.glsl()});
    }
    for (self.program.functions) |f| {
        try self.declareGlobal(&seen, f.name, f.offset);
        var params: std.StringHashMapUnmanaged(void) = .empty;
        defer params.deinit(self.arena);
        for (f.params) |p| {
            self.checkName(p.name, p.offset);
            const gop = try params.getOrPut(self.arena, p.name);
            if (gop.found_existing) {
                self.diagnostics.report(p.offset, "`{s}` is already a parameter of `{s}`", .{ p.name, f.name });
            }
        }
    }

    // The block's own name goes into the same pool - it is a `cbuffer` name
    // in one language and a block name in the other, and neither lets it
    // clash - and its fields are reachable without it, so they do too.
    for (self.program.blocks) |*block| {
        try self.declareGlobal(&seen, block.name, block.offset);
        try Slots.clash(self, &block_slots, block.slot, block.offset, "uniform blocks");
        try self.layOutBlock(block, &seen);
    }
}

fn declareGlobal(
    self: *Sema,
    seen: *std.StringHashMapUnmanaged(u32),
    text: []const u8,
    offset: u32,
) Allocator.Error!void {
    self.checkName(text, offset);
    const gop = try seen.getOrPut(self.arena, text);
    if (gop.found_existing) {
        self.diagnostics.report(offset, "`{s}` is declared twice", .{text});
    }
    gop.value_ptr.* = offset;
}

/// Where a field of a uniform block starts, and how big the block is.
///
/// The rules of `std140`: a value is aligned to its own size, up to sixteen
/// bytes, a matrix is a register per column, and the block is rounded up to
/// sixteen. That is what OpenGL, WebGL and Vulkan use, and the HLSL emitter
/// pins every member of a Direct3D constant buffer to the same offset.
fn layOutBlock(
    self: *Sema,
    block: *ast.UniformBlock,
    seen: *std.StringHashMapUnmanaged(u32),
) Allocator.Error!void {
    var offset: u32 = 0;
    for (block.fields) |*field| {
        try self.declareGlobal(seen, field.name, field.offset);
        if (!field.ty.isNumeric()) {
            self.diagnostics.report(field.offset, "a uniform block holds numbers, not {s}", .{field.ty.glsl()});
            continue;
        }
        // An array starts on a register, and so does what comes after it.
        const alignment = if (field.count > 0) 16 else field.ty.alignmentInBlock();
        offset = std.mem.alignForward(u32, offset, alignment);
        field.byte_offset = offset;
        offset += field.size();
        if (field.count > 0) offset = std.mem.alignForward(u32, offset, 16);
        if (field.default) |written| {
            if (field.count > 0) {
                self.diagnostics.report(written.offset, "an array has no first value; the program fills it", .{});
                continue;
            }
            try self.defaultOf(field, written);
        }
    }
    block.size = std.mem.alignForward(u32, offset, 16);
}

/// Work out a field's first value, which is written in numbers: a number, a
/// number negated, or a vector made of them - `vec4(1.0)`, `vec2(0.5, -1)`.
/// Nothing a shader computes, because nothing runs to compute it: the numbers
/// go to the program filling the buffer, not to a GPU.
fn defaultOf(self: *Sema, field: *ast.BlockField, written: *const ast.Expr) Allocator.Error!void {
    if (field.ty.isMatrix()) {
        self.diagnostics.report(written.offset, "a matrix field has no first value: there is no matrix literal to write it with", .{});
        return;
    }
    var values: [16]f32 = undefined;
    const got = literal(written, &values) orelse {
        self.diagnostics.report(written.offset, "a field's first value is written in numbers - a {s} of them - and nothing else", .{field.ty.glsl()});
        return;
    };
    const fits = switch (field.ty) {
        .float => got.ty == .float or got.ty == .int,
        .int, .uint => got.ty == .int,
        else => got.ty == field.ty,
    };
    if (!fits) {
        self.diagnostics.report(written.offset, "this is {s}, and the field is {s}", .{ got.ty.glsl(), field.ty.glsl() });
        return;
    }
    field.default_values = try self.arena.dupe(f32, values[0..got.len]);
}

/// What a value written in numbers is, and how many floats it came to.
const Literal = struct { ty: ast.Type, len: u32 };

/// The floats `expr` comes to, into `out`, or null when it is anything but
/// numbers: a number, a negated one, or a vector's constructor of them,
/// one argument filling every component.
fn literal(expr: *const ast.Expr, out: *[16]f32) ?Literal {
    switch (expr.kind) {
        .number => |number| {
            out[0] = std.fmt.parseFloat(f32, number.bytes) catch return null;
            return .{ .ty = if (number.is_float) .float else .int, .len = 1 };
        },
        .unary => |unary| {
            if (unary.op != .negate) return null;
            const got = literal(unary.operand, out) orelse return null;
            for (out[0..got.len]) |*value| value.* = -value.*;
            return got;
        },
        .call => |call| {
            const ty = ast.Type.fromName(call.name) orelse return null;
            switch (ty) {
                .int, .float, .vec2, .vec3, .vec4 => {},
                else => return null,
            }
            var given: [16]f32 = undefined;
            var count: u32 = 0;
            for (call.args) |arg| {
                var one: [16]f32 = undefined;
                const got = literal(arg, &one) orelse return null;
                if (count + got.len > given.len) return null;
                @memcpy(given[count..][0..got.len], one[0..got.len]);
                count += got.len;
            }
            const width = ty.components();
            if (count == 1) {
                @memset(out[0..width], given[0]);
            } else if (count == width) {
                @memcpy(out[0..width], given[0..width]);
            } else return null;
            return .{ .ty = ty, .len = width };
        },
        else => return null,
    }
}

/// Names a shader may not take, because one of the languages it becomes
/// already means something by them: every keyword and every word reserved
/// for later of GLSL 3.30, GLSL ES 3.00 and HLSL, as their specifications
/// list them - a driver refuses `packed` in a 3.30 shader though the
/// reference compiler lets it by - and the built-in functions of each that
/// one of the compilers this library is tried with refuses as a name
/// somewhere: GLSL ES will not have a constant called `length`, nor HLSL a
/// function called `clip`. A built-in that every one of them lets a shader
/// hide - `noise`, `lerp` as a local - is not here: hiding it is harmless
/// unless the emitter calls it, and what the emitter calls is
/// `emitter_words`.
const reserved = std.StaticStringMap(void).initComptime(.{
    .{"AppendStructuredBuffer"}, .{"BlendState"},             .{"Buffer"},                  .{"ByteAddressBuffer"},
    .{"CompileShader"},          .{"ComputeShader"},          .{"ConsumeStructuredBuffer"}, .{"D3DCOLORtoUBYTE4"},
    .{"DepthStencilState"},      .{"DepthStencilView"},       .{"DomainShader"},            .{"GeometryShader"},
    .{"Hullshader"},             .{"InputPatch"},             .{"LineStream"},              .{"NULL"},
    .{"OutputPatch"},            .{"PixelShader"},            .{"PointStream"},             .{"RWBuffer"},
    .{"RWByteAddressBuffer"},    .{"RWStructuredBuffer"},     .{"RWTexture2D"},             .{"RasterizerState"},
    .{"RenderTargetView"},       .{"SamplerComparisonState"}, .{"SamplerState"},            .{"StructuredBuffer"},
    .{"Texture1D"},              .{"Texture2D"},              .{"Texture2DArray"},          .{"Texture3D"},
    .{"TextureCube"},            .{"TriangleStream"},         .{"VertexShader"},            .{"abs"},
    .{"acos"},                   .{"acosh"},                  .{"active"},                  .{"all"},
    .{"any"},                    .{"asin"},                   .{"asinh"},                   .{"asm"},
    .{"atan"},                   .{"atanh"},                  .{"atomic_uint"},             .{"attribute"},
    .{"auto"},                   .{"break"},                  .{"buffer"},                  .{"case"},
    .{"cast"},                   .{"catch"},                  .{"cbuffer"},                 .{"ceil"},
    .{"centroid"},               .{"char"},                   .{"clamp"},                   .{"class"},
    .{"clip"},                   .{"coherent"},               .{"column_major"},            .{"common"},
    .{"compile"},                .{"compile_fragment"},       .{"const"},                   .{"const_cast"},
    .{"continue"},               .{"cos"},                    .{"cosh"},                    .{"cross"},
    .{"dFdx"},                   .{"dFdy"},                   .{"ddx"},                     .{"ddx_coarse"},
    .{"ddx_fine"},               .{"ddy"},                    .{"ddy_coarse"},              .{"ddy_fine"},
    .{"default"},                .{"degrees"},                .{"delete"},                  .{"determinant"},
    .{"discard"},                .{"distance"},               .{"do"},                      .{"dot"},
    .{"double"},                 .{"dword"},                  .{"dynamic_cast"},            .{"else"},
    .{"enum"},                   .{"equal"},                  .{"exp"},                     .{"exp2"},
    .{"explicit"},               .{"export"},                 .{"extern"},                  .{"external"},
    .{"faceforward"},            .{"false"},                  .{"filter"},                  .{"fixed"},
    .{"flat"},                   .{"floatBitsToInt"},         .{"floatBitsToUint"},         .{"floor"},
    .{"for"},                    .{"fract"},                  .{"friend"},                  .{"fwidth"},
    .{"fxgroup"},                .{"goto"},                   .{"greaterThan"},             .{"greaterThanEqual"},
    .{"groupshared"},            .{"half"},                   .{"highp"},                   .{"if"},
    .{"imageLoad"},              .{"imageStore"},             .{"in"},                      .{"inline"},
    .{"inout"},                  .{"input"},                  .{"intBitsToFloat"},          .{"interface"},
    .{"invariant"},              .{"inverse"},                .{"inversesqrt"},             .{"isinf"},
    .{"isnan"},                  .{"layout"},                 .{"length"},                  .{"lessThan"},
    .{"lessThanEqual"},          .{"line"},                   .{"lineadj"},                 .{"linear"},
    .{"log"},                    .{"log2"},                   .{"long"},                    .{"lowp"},
    .{"main"},                   .{"matrix"},                 .{"matrixCompMult"},          .{"max"},
    .{"mediump"},                .{"memoryBarrier"},          .{"min"},                     .{"min10float"},
    .{"min12int"},               .{"min16float"},             .{"min16int"},                .{"min16uint"},
    .{"mix"},                    .{"mod"},                    .{"modf"},                    .{"mutable"},
    .{"namespace"},              .{"new"},                    .{"noinline"},                .{"nointerpolation"},
    .{"noise2"},                 .{"noise3"},                 .{"noise4"},                  .{"noperspective"},
    .{"normalize"},              .{"not"},                    .{"notEqual"},                .{"operator"},
    .{"out"},                    .{"outerProduct"},           .{"output"},                  .{"packHalf2x16"},
    .{"packSnorm2x16"},          .{"packUnorm2x16"},          .{"packed"},                  .{"packoffset"},
    .{"partition"},              .{"pass"},                   .{"patch"},                   .{"pixelfragment"},
    .{"point"},                  .{"pow"},                    .{"precise"},                 .{"precision"},
    .{"private"},                .{"protected"},              .{"public"},                  .{"radians"},
    .{"readonly"},               .{"reflect"},                .{"refract"},                 .{"register"},
    .{"reinterpret_cast"},       .{"resource"},               .{"restrict"},                .{"return"},
    .{"round"},                  .{"roundEven"},              .{"row_major"},               .{"sample"},
    .{"sampler"},                .{"shared"},                 .{"short"},                   .{"sign"},
    .{"signed"},                 .{"sin"},                    .{"sinh"},                    .{"sizeof"},
    .{"smooth"},                 .{"smoothstep"},             .{"snorm"},                   .{"sqrt"},
    .{"stateblock"},             .{"stateblock_state"},       .{"static"},                  .{"static_cast"},
    .{"step"},                   .{"string"},                 .{"struct"},                  .{"subroutine"},
    .{"superp"},                 .{"switch"},                 .{"tan"},                     .{"tanh"},
    .{"tbuffer"},                .{"technique"},              .{"technique10"},             .{"technique11"},
    .{"template"},               .{"texelFetch"},             .{"texelFetchOffset"},        .{"texture"},
    .{"texture1D"},              .{"texture2D"},              .{"texture3D"},               .{"textureCube"},
    .{"textureGather"},          .{"textureGatherOffset"},    .{"textureGatherOffsets"},    .{"textureGrad"},
    .{"textureGradOffset"},      .{"textureLod"},             .{"textureLodOffset"},        .{"textureOffset"},
    .{"textureProj"},            .{"textureProjGrad"},        .{"textureProjGradOffset"},   .{"textureProjLod"},
    .{"textureProjLodOffset"},   .{"textureProjOffset"},      .{"textureSize"},             .{"this"},
    .{"throw"},                  .{"transpose"},              .{"triangle"},                .{"triangleadj"},
    .{"true"},                   .{"trunc"},                  .{"try"},                     .{"typedef"},
    .{"typename"},               .{"uint"},                   .{"uintBitsToFloat"},         .{"uniform"},
    .{"union"},                  .{"unorm"},                  .{"unpackHalf2x16"},          .{"unpackSnorm2x16"},
    .{"unpackUnorm2x16"},        .{"unsigned"},               .{"using"},                   .{"varying"},
    .{"vector"},                 .{"vertexfragment"},         .{"virtual"},                 .{"volatile"},
    .{"while"},                  .{"writeonly"},
    // What the language itself writes to, and what the emitters write.
                 .{"position"},                .{"target"},
    .{"mul"},                    .{"gl_Position"},            .{"gl_FragCoord"},            .{"gl_VertexID"},
    .{"gl_InstanceID"},
});

/// Every function a builtin is written as in either language - `lerp` for
/// `mix`, `frac`, `dFdx`, and the names in a template, `floor` in HLSL's
/// `mod` - which a name of the shader's would hide where the call is written.
const emitter_words = blk: {
    @setEvalBranchQuota(100_000);
    var words: []const []const u8 = &.{};
    for (builtins.table) |row| {
        for ([_]builtins.Text{ row.glsl, row.hlsl }) |text| switch (text) {
            .same => {},
            .call => |name| words = words ++ .{name},
            .call_by_arity => |by| words = words ++ .{ by.one, by.two },
            .template => |template| {
                var at = 0;
                while (at < template.len) {
                    if (!std.ascii.isAlphabetic(template[at])) {
                        at += 1;
                        continue;
                    }
                    const first = at;
                    while (at < template.len and (std.ascii.isAlphanumeric(template[at]) or template[at] == '_')) at += 1;
                    words = words ++ .{template[first..at]};
                }
            },
        };
    }
    var pairs: [words.len]struct { []const u8 } = undefined;
    for (words, 0..) |word, i| pairs[i] = .{word};
    break :blk std.StaticStringMap(void).initComptime(pairs);
};

/// A type of GLSL's or HLSL's spelled with numbers, which neither lets a
/// name be: `dvec3`, `mat2x3`, `float4x4`, `min16float2`, `sampler2DArray`.
fn isTargetType(text: []const u8) bool {
    const numbered = [_][]const u8{ "bool", "int", "uint", "dword", "half", "float", "double", "min16float", "min10float", "min16int", "min12int", "min16uint" };
    for (numbered) |base| {
        if (!std.mem.startsWith(u8, text, base)) continue;
        const rest = text[base.len..];
        if (rest.len == 1 and inRange(rest[0], '1', '4')) return true;
        if (rest.len == 3 and inRange(rest[0], '1', '4') and rest[1] == 'x' and inRange(rest[2], '1', '4')) return true;
    }
    for ([_][]const u8{ "vec", "ivec", "uvec", "bvec", "dvec", "hvec", "fvec" }) |base| {
        if (text.len == base.len + 1 and std.mem.startsWith(u8, text, base) and inRange(text[base.len], '2', '4')) return true;
    }
    for ([_][]const u8{ "mat", "dmat" }) |base| {
        if (!std.mem.startsWith(u8, text, base)) continue;
        const rest = text[base.len..];
        if (rest.len == 1 and inRange(rest[0], '2', '4')) return true;
        if (rest.len == 3 and inRange(rest[0], '2', '4') and rest[1] == 'x' and inRange(rest[2], '2', '4')) return true;
    }
    var kind = text;
    if (kind.len > 0 and (kind[0] == 'i' or kind[0] == 'u')) kind = kind[1..];
    for ([_][]const u8{ "sampler", "image" }) |base| {
        if (!std.mem.startsWith(u8, kind, base)) continue;
        var shape = kind[base.len..];
        if (std.mem.endsWith(u8, shape, "Shadow")) shape = shape[0 .. shape.len - "Shadow".len];
        for ([_][]const u8{ "1D", "2D", "3D", "Cube", "2DRect", "3DRect", "Buffer", "2DMS", "1DArray", "2DArray", "CubeArray", "2DMSArray" }) |known| {
            if (std.mem.eql(u8, shape, known)) return true;
        }
    }
    return false;
}

fn inRange(c: u8, low: u8, high: u8) bool {
    return c >= low and c <= high;
}

fn checkName(self: *Sema, text: []const u8, offset: u32) void {
    if (ast.Type.fromName(text) != null) {
        self.diagnostics.report(offset, "`{s}` is a type, so nothing may be called that", .{text});
        return;
    }
    if (builtins.find(text) != null) {
        self.diagnostics.report(offset, "`{s}` is a function this language brings with it", .{text});
        return;
    }
    if (reserved.has(text) or emitter_words.has(text) or isTargetType(text)) {
        self.diagnostics.report(offset, "`{s}` means something to GLSL or to HLSL, so it cannot be a name here", .{text});
        return;
    }
    // GLSL keeps every name with two underscores in a row for itself.
    if (std.mem.find(u8, text, "__") != null) {
        self.diagnostics.report(offset, "`{s}` has two underscores in a row, which GLSL keeps for itself", .{text});
        return;
    }
    if (std.ascii.startsWithIgnoreCase(text, "fluxion") or std.mem.startsWith(u8, text, "gl_")) {
        self.diagnostics.report(offset, "names starting `{s}` are the emitter's, not yours", .{
            if (std.mem.startsWith(u8, text, "gl_")) "gl_" else "fluxion",
        });
    }
}

// -------------------------------------------------------------------------
// Statements
// -------------------------------------------------------------------------

fn body(self: *Sema, statements: []ast.Stmt) Error!void {
    self.depth += 1;
    defer self.popScope();
    for (statements) |*stmt| try self.statement(stmt);
}

fn popScope(self: *Sema) void {
    var keep: usize = self.locals.items.len;
    while (keep > 0 and self.locals.items[keep - 1].depth >= self.depth) keep -= 1;
    self.locals.shrinkRetainingCapacity(keep);
    self.depth -= 1;
}

fn statement(self: *Sema, stmt: *ast.Stmt) Error!void {
    switch (stmt.kind) {
        .declare => |*declared| try self.declareStatement(declared, stmt.offset),
        .assign => |*assign| try self.assignment(assign, stmt.offset),
        .expression => |call| {
            const ty = try self.expression(call);
            _ = ty;
            if (call.kind != .call) {
                self.diagnostics.report(stmt.offset, "this does nothing", .{});
            }
        },
        .conditional => |*branch| {
            const ty = try self.expression(branch.cond);
            if (ty != .void and ty != .bool) {
                self.diagnostics.report(branch.cond.offset, "an `if` takes a bool, not {s}", .{ty.glsl()});
            }
            try self.body(branch.then);
            if (branch.otherwise) |otherwise| try self.body(otherwise);
        },
        .loop => |*it| {
            self.depth += 1;
            defer self.popScope();
            if (it.init) |*declared| try self.declareStatement(declared, stmt.offset);
            if (it.cond) |cond| {
                const ty = try self.expression(cond);
                if (ty != .void and ty != .bool) {
                    self.diagnostics.report(cond.offset, "a `for` runs while a bool is true, not {s}", .{ty.glsl()});
                }
            }
            if (it.step) |*step| try self.assignment(step, stmt.offset);
            try self.body(it.body);
        },
        .while_loop => |*it| {
            const ty = try self.expression(it.cond);
            if (ty != .void and ty != .bool) {
                self.diagnostics.report(it.cond.offset, "a `while` runs while a bool is true, not {s}", .{ty.glsl()});
            }
            try self.body(it.body);
        },
        .ret => |value| {
            if (self.where != .function) {
                self.diagnostics.report(stmt.offset, "a stage ends when it ends; there is nothing to return to", .{});
                return;
            }
            if (value) |expr| {
                const ty = try self.expression(expr);
                _ = self.coerce(expr, self.returns, ty, "this return");
            } else if (self.returns != .void) {
                self.diagnostics.report(stmt.offset, "this returns {s}, so it needs a value", .{self.returns.glsl()});
            }
        },
        .discard => if (self.where != .fragment) {
            self.diagnostics.report(stmt.offset, "only the fragment stage can `discard`", .{});
        },
        .block => |inner| try self.body(inner),
    }
}

fn declareStatement(self: *Sema, declared: *ast.Stmt.Declare, offset: u32) Error!void {
    if (declared.ty.isTexture() or declared.ty == .void) {
        self.diagnostics.report(offset, "a local cannot be {s}", .{declared.ty.glsl()});
    }
    if (declared.value) |value| {
        const ty = try self.expression(value);
        _ = self.coerce(value, declared.ty, ty, "this value");
    }
    try self.declareLocal(declared.name, declared.ty, offset);
}

fn declareLocal(self: *Sema, text: []const u8, ty: ast.Type, offset: u32) Error!void {
    self.checkName(text, offset);
    for (self.locals.items) |local| {
        if (local.depth == self.depth and std.mem.eql(u8, local.name, text)) {
            self.diagnostics.report(offset, "`{s}` is already declared here", .{text});
        }
    }
    try self.locals.append(self.arena, .{ .name = text, .ty = ty, .depth = self.depth });
}

fn assignment(self: *Sema, assign: *ast.Stmt.Assign, offset: u32) Error!void {
    const target = try self.expression(assign.target);
    const value = try self.expression(assign.value);
    if (!self.isAssignable(assign.target)) return;

    // The target went wrong and has already been complained about; saying
    // that a value is not a `void` on top of it helps nobody.
    if (target == .void) return;

    if (self.where == .vertex) {
        var base = assign.target;
        while (base.kind == .field) base = base.kind.field.base;
        if (base.kind == .name) {
            if (base.kind.name.binding == .varying) {
                const index = base.kind.name.binding.varying;
                if (index < self.written_varyings.len) self.written_varyings[index] = true;
            }
        }
    }

    if (assign.op.binary()) |op| {
        // `a += b` is `a = a + b`, so it is checked as one.
        var given = value;
        if (target.scalar() == .uint and self.coerceQuietly(assign.value, .uint, value)) given = .uint;
        const result = self.binaryResult(op, target, given, assign.value.offset) orelse return;
        if (result != target) {
            self.diagnostics.report(offset, "`{s}` on {s} and {s} gives {s}, which is not what it is being assigned to", .{
                assign.op.spelling(), target.glsl(), given.glsl(), result.glsl(),
            });
        }
        return;
    }
    _ = self.coerce(assign.value, target, value, "this value");
}

/// Can this be written to, and by this stage?
fn isAssignable(self: *Sema, target: *ast.Expr) bool {
    var base = target;
    while (true) switch (base.kind) {
        .field => |f| base = f.base,
        .index => |i| base = i.base,
        else => break,
    };
    if (base.kind != .name) {
        self.diagnostics.report(target.offset, "this is a value, and a value cannot be assigned to", .{});
        return false;
    }
    return switch (base.kind.name.binding) {
        .local, .private => true,
        .position, .target, .varying, .frag_depth => true,
        .attribute => {
            self.diagnostics.report(target.offset, "an attribute is what the vertex buffer said; it cannot be written", .{});
            return false;
        },
        .uniform_field => {
            self.diagnostics.report(target.offset, "a uniform is what the program uploaded; it cannot be written", .{});
            return false;
        },
        .constant => {
            self.diagnostics.report(target.offset, "a constant cannot be written", .{});
            return false;
        },
        .texture, .vertex_index, .instance_index, .frag_coord, .front_facing => {
            self.diagnostics.report(target.offset, "this cannot be written", .{});
            return false;
        },
    };
}

/// Does every path through these statements return?
fn returnsEverywhere(statements: []const ast.Stmt) bool {
    for (statements) |stmt| {
        switch (stmt.kind) {
            .ret => return true,
            .block => |inner| if (returnsEverywhere(inner)) return true,
            .conditional => |branch| {
                const otherwise = branch.otherwise orelse continue;
                if (returnsEverywhere(branch.then) and returnsEverywhere(otherwise)) return true;
            },
            // A loop may run no times, so it promises nothing.
            else => {},
        }
    }
    return false;
}

/// Is `what` written anywhere in here? What an emitter asks of a stage's
/// body about `frag_depth`, which it then starts from the rasterizer's.
pub fn writesTo(statements: []const ast.Stmt, what: std.meta.Tag(ast.Binding)) bool {
    for (statements) |stmt| {
        switch (stmt.kind) {
            .assign => |assign| {
                var base = assign.target;
                while (base.kind == .field) base = base.kind.field.base;
                if (base.kind == .name and std.meta.activeTag(base.kind.name.binding) == what) return true;
            },
            .block => |inner| if (writesTo(inner, what)) return true,
            .conditional => |branch| {
                if (writesTo(branch.then, what)) return true;
                if (branch.otherwise) |otherwise| if (writesTo(otherwise, what)) return true;
            },
            .loop => |it| if (writesTo(it.body, what)) return true,
            .while_loop => |it| if (writesTo(it.body, what)) return true,
            else => {},
        }
    }
    return false;
}

// -------------------------------------------------------------------------
// Expressions
// -------------------------------------------------------------------------

fn expression(self: *Sema, expr: *ast.Expr) Error!ast.Type {
    expr.ty = switch (expr.kind) {
        .number => |number| if (number.is_unsigned) .uint else if (number.is_float) .float else .int,
        .boolean => .bool,
        .name => try self.nameExpr(expr),
        .field => try self.fieldExpr(expr),
        .call => try self.callExpr(expr),
        .index => try self.indexExpr(expr),
        .unary => |unary| blk: {
            const ty = try self.expression(unary.operand);
            if (ty == .void) break :blk .void;
            switch (unary.op) {
                .negate => if (!ty.isNumeric()) {
                    self.diagnostics.report(expr.offset, "there is no negative of a {s}", .{ty.glsl()});
                    break :blk .void;
                },
                .not => if (ty != .bool) {
                    self.diagnostics.report(expr.offset, "`!` takes a bool, not {s}", .{ty.glsl()});
                    break :blk .void;
                },
                .bit_not => if (!ty.isInteger()) {
                    self.diagnostics.report(expr.offset, "`~` turns over the bits of whole numbers, not of {s}", .{ty.glsl()});
                    break :blk .void;
                },
            }
            break :blk ty;
        },
        .binary => |binary| blk: {
            var lhs = try self.expression(binary.lhs);
            var rhs = try self.expression(binary.rhs);
            // A whole number written beside a `uint` is one.
            if (rhs.scalar() == .uint and self.coerceQuietly(binary.lhs, .uint, lhs)) lhs = .uint;
            if (lhs.scalar() == .uint and self.coerceQuietly(binary.rhs, .uint, rhs)) rhs = .uint;
            break :blk self.binaryResult(binary.op, lhs, rhs, expr.offset) orelse .void;
        },
        .ternary => |ternary| blk: {
            const cond = try self.expression(ternary.cond);
            const then = try self.expression(ternary.then);
            const other = try self.expression(ternary.other);
            if (cond != .void and cond != .bool) {
                self.diagnostics.report(ternary.cond.offset, "the question in `?:` is a bool, not {s}", .{cond.glsl()});
            }
            if (then == .void or other == .void) break :blk .void;
            if (then != other) {
                // One side an integer literal and the other a float is the
                // usual way in, and it costs nothing to allow it.
                if (self.coerceQuietly(ternary.then, other, then)) break :blk other;
                if (self.coerceQuietly(ternary.other, then, other)) break :blk then;
                self.diagnostics.report(expr.offset, "the two answers of `?:` are {s} and {s}", .{ then.glsl(), other.glsl() });
                break :blk .void;
            }
            break :blk then;
        },
    };
    return expr.ty;
}

fn nameExpr(self: *Sema, expr: *ast.Expr) Error!ast.Type {
    const text = expr.kind.name.text;

    // A local shadows everything, and the newest one wins.
    var i = self.locals.items.len;
    while (i > 0) {
        i -= 1;
        const local = self.locals.items[i];
        if (std.mem.eql(u8, local.name, text)) {
            expr.kind.name.binding = .local;
            return local.ty;
        }
    }

    for (self.program.constants, 0..) |c, index| {
        if (std.mem.eql(u8, c.name, text)) {
            expr.kind.name.binding = .{ .constant = @intCast(index) };
            return c.ty;
        }
    }
    for (self.program.privates, 0..) |p, index| {
        if (std.mem.eql(u8, p.name, text)) {
            expr.kind.name.binding = .{ .private = @intCast(index) };
            return p.ty;
        }
    }
    for (self.program.blocks, 0..) |block, bi| {
        for (block.fields, 0..) |f, fi| {
            if (std.mem.eql(u8, f.name, text)) {
                expr.kind.name.binding = .{ .uniform_field = .{ .block = @intCast(bi), .field = @intCast(fi) } };
                if (bi < self.used_blocks.len) self.used_blocks[bi] = true;
                if (f.count > 0 and !self.indexing) {
                    self.diagnostics.report(expr.offset, "`{s}` is an array of {d}; it is read an element at a time: `{s}[i]`", .{ text, f.count, text });
                    return .void;
                }
                return f.ty;
            }
        }
    }
    for (self.program.textures, 0..) |t, index| {
        if (std.mem.eql(u8, t.name, text)) {
            expr.kind.name.binding = .{ .texture = @intCast(index) };
            if (index < self.used_textures.len) self.used_textures[index] = true;
            return t.ty;
        }
    }

    // Everything below here belongs to a stage.
    for (self.program.attributes, 0..) |a, index| {
        if (std.mem.eql(u8, a.name, text)) {
            if (self.where != .vertex) {
                self.diagnostics.report(expr.offset, "`{s}` is an attribute, which only the vertex stage has", .{text});
                return .void;
            }
            expr.kind.name.binding = .{ .attribute = @intCast(index) };
            return a.ty;
        }
    }
    for (self.program.varyings, 0..) |v, index| {
        if (std.mem.eql(u8, v.name, text)) {
            if (self.where == .function) {
                self.diagnostics.report(expr.offset, "`{s}` is a varying, and a function is shared by both stages; pass it in", .{text});
                return .void;
            }
            expr.kind.name.binding = .{ .varying = @intCast(index) };
            return v.ty;
        }
    }

    if (std.mem.eql(u8, text, "position")) {
        if (self.where != .vertex) {
            self.diagnostics.report(expr.offset, "`position` belongs to the vertex stage", .{});
            return .void;
        }
        expr.kind.name.binding = .position;
        return .vec4;
    }
    if (std.mem.eql(u8, text, "target")) {
        if (self.where != .fragment) {
            self.diagnostics.report(expr.offset, "`target` belongs to the fragment stage", .{});
            return .void;
        }
        if (self.program.depth_only) {
            self.diagnostics.report(expr.offset, "this shader gives no colour - it was compiled depth only - so there is no `target`", .{});
            return .void;
        }
        expr.kind.name.binding = .target;
        return .vec4;
    }
    if (std.mem.eql(u8, text, "vertex_index") or std.mem.eql(u8, text, "instance_index")) {
        if (self.where != .vertex) {
            self.diagnostics.report(expr.offset, "`{s}` belongs to the vertex stage", .{text});
            return .void;
        }
        expr.kind.name.binding = if (text[0] == 'v') .vertex_index else .instance_index;
        return .int;
    }
    // The fragment stage's own: what it is drawn at and from, and the
    // depth it may give instead of the rasterizer's.
    const fragment_names = [_]struct { []const u8, ast.Binding, ast.Type }{
        .{ "frag_depth", .frag_depth, .float },
        .{ "frag_coord", .frag_coord, .vec2 },
        .{ "front_facing", .front_facing, .bool },
    };
    for (fragment_names) |one| {
        if (!std.mem.eql(u8, text, one[0])) continue;
        if (self.where != .fragment) {
            self.diagnostics.report(expr.offset, "`{s}` belongs to the fragment stage", .{text});
            return .void;
        }
        expr.kind.name.binding = one[1];
        return one[2];
    }

    self.diagnostics.report(expr.offset, "`{s}` is not anything this shader declared", .{text});
    return .void;
}

/// One element of an array: a uniform block's array field, by an `int`.
/// The element type, or `.void` for what is not one.
fn indexExpr(self: *Sema, expr: *ast.Expr) Error!ast.Type {
    const index = expr.kind.index;
    const array = self.arrayField(index.base) orelse {
        _ = try self.expression(index.base);
        self.diagnostics.report(expr.offset, "only an array has elements, and an array is a field of a uniform block", .{});
        return .void;
    };
    self.indexing = true;
    const element = try self.expression(index.base);
    self.indexing = false;

    const which = try self.expression(index.index);
    if (which != .void and which != .int and which != .uint) {
        self.diagnostics.report(index.index.offset, "an element is chosen by an int, not {s}", .{which.glsl()});
        return .void;
    }
    if (index.index.kind == .number) {
        const at = std.fmt.parseInt(u32, index.index.kind.number.bytes, 10) catch std.math.maxInt(u32);
        if (at >= array.count) {
            self.diagnostics.report(index.index.offset, "`{s}` has {d} elements, from nought to {d}", .{ array.name, array.count, array.count - 1 });
            return .void;
        }
    }
    return element;
}

/// The array field `base` names, if it names one.
fn arrayField(self: *Sema, base: *const ast.Expr) ?ast.BlockField {
    if (base.kind != .name) return null;
    const text = base.kind.name.text;
    // A local of the same name hides the field.
    for (self.locals.items) |local| {
        if (std.mem.eql(u8, local.name, text)) return null;
    }
    for (self.program.blocks) |block| {
        for (block.fields) |f| {
            if (std.mem.eql(u8, f.name, text)) return if (f.count > 0) f else null;
        }
    }
    return null;
}

/// A field is a swizzle, because the only things with parts are vectors.
fn fieldExpr(self: *Sema, expr: *ast.Expr) Error!ast.Type {
    const base = try self.expression(expr.kind.field.base);
    if (base == .void) return .void;
    const letters = expr.kind.field.name;

    if (!base.isAnyVector()) {
        self.diagnostics.report(expr.offset, "a {s} has no `{s}`; only a vector has parts", .{ base.glsl(), letters });
        return .void;
    }
    if (letters.len > 4) {
        self.diagnostics.report(expr.offset, "`{s}` is more than four components", .{letters});
        return .void;
    }

    const width = base.components();
    var set: ?[]const u8 = null;
    for (letters) |letter| {
        const from: []const u8 = if (std.mem.findScalar(u8, "xyzw", letter) != null)
            "xyzw"
        else if (std.mem.findScalar(u8, "rgba", letter) != null)
            "rgba"
        else {
            self.diagnostics.report(expr.offset, "`{c}` is not a component; they are `xyzw` or `rgba`", .{letter});
            return .void;
        };
        if (set) |already| {
            if (already.ptr != from.ptr) {
                self.diagnostics.report(expr.offset, "`{s}` mixes `xyzw` with `rgba`", .{letters});
                return .void;
            }
        } else set = from;

        const at = std.mem.findScalar(u8, from, letter).?;
        if (at >= width) {
            self.diagnostics.report(expr.offset, "a {s} has no `{c}`", .{ base.glsl(), letter });
            return .void;
        }
    }

    return ast.Type.vectorOf(base.scalar(), @intCast(letters.len)).?;
}

// -------------------------------------------------------------------------
// Calls
// -------------------------------------------------------------------------

fn callExpr(self: *Sema, expr: *ast.Expr) Error!ast.Type {
    const called = expr.kind.call;

    if (ast.Type.fromName(called.name)) |ty| return self.construct(expr, ty);

    for (self.program.functions, 0..) |f, index| {
        if (!std.mem.eql(u8, f.name, called.name)) continue;
        expr.kind.call.target = .{ .user = @intCast(index) };
        if (called.args.len != f.params.len) {
            self.diagnostics.report(expr.offset, "`{s}` takes {d} argument{s}, and this passes {d}", .{
                f.name, f.params.len, if (f.params.len == 1) "" else "s", called.args.len,
            });
        }
        for (called.args, 0..) |arg, i| {
            const ty = try self.expression(arg);
            if (i < f.params.len) _ = self.coerce(arg, f.params[i].ty, ty, "this argument");
        }
        return f.returns;
    }

    const found = builtins.find(called.name) orelse {
        self.diagnostics.report(expr.offset, "nothing here is called `{s}`", .{called.name});
        for (called.args) |arg| _ = try self.expression(arg);
        return .void;
    };
    expr.kind.call.target = .{ .builtin = found.builtin };
    return self.builtinCall(expr, found);
}

fn builtinCall(self: *Sema, expr: *ast.Expr, found: *const builtins.Row) Error!ast.Type {
    const args = expr.kind.call.args;
    const builtin = found.builtin;

    var types = try self.arena.alloc(ast.Type, args.len);
    for (args, types) |arg, *ty| ty.* = try self.expression(arg);

    if (args.len < found.min_args or args.len > found.max_args) {
        if (found.min_args == found.max_args) {
            self.diagnostics.report(expr.offset, "`{t}` takes {d} argument{s}, and this passes {d}", .{
                builtin, found.min_args, if (found.min_args == 1) "" else "s", args.len,
            });
        } else {
            self.diagnostics.report(expr.offset, "`{t}` takes {d} or {d} arguments, and this passes {d}", .{
                builtin, found.min_args, found.max_args, args.len,
            });
        }
        return .void;
    }
    for (types) |ty| if (ty == .void) return .void;

    switch (found.typing) {
        .sample, .sample_level => {
            if (types[0] == .texture2d_shadow) {
                self.diagnostics.report(args[0].offset, "`{t}` reads a texture2d, and a texture2d_shadow is read with `sample_compare`", .{builtin});
                return .void;
            }
            if (types[0] != .texture2d and types[0] != .texture3d and types[0] != .texture2d_array and types[0] != .texture_cube) {
                self.diagnostics.report(args[0].offset, "`{t}` reads a texture, and this is {s}", .{ builtin, types[0].glsl() });
                return .void;
            }
            // A place on a picture, in a volume, or on a layer.
            if (!self.coerce(args[1], types[0].coordinate(), types[1], "the coordinate")) return .void;
            if (found.typing == .sample_level and !self.coerce(args[2], .float, types[2], if (builtin == .sample_bias) "the bias" else "the level")) return .void;
            return .vec4;
        },
        .sample_compare => {
            if (types[0] != .texture2d_shadow) {
                self.diagnostics.report(args[0].offset, "`sample_compare` compares with a texture2d_shadow, and this is {s}", .{if (types[0] == .texture2d) "a texture2d" else types[0].glsl()});
                return .void;
            }
            if (!self.coerce(args[1], .vec2, types[1], "the coordinate")) return .void;
            if (!self.coerce(args[2], .float, types[2], "the depth")) return .void;
            return .float;
        },
        .texel_fetch, .texture_size => {
            const t = types[0];
            if (t == .texture2d_shadow) {
                self.diagnostics.report(args[0].offset, "`{t}` reads a texture2d, and a texture2d_shadow is read with `sample_compare`", .{builtin});
                return .void;
            }
            if (!t.isTexture()) {
                self.diagnostics.report(args[0].offset, "`{t}` reads a texture, and this is {s}", .{ builtin, t.glsl() });
                return .void;
            }
            // A place on a picture is two whole numbers, in a volume or on a
            // layer three; a cube's face is a square.
            if (t == .texture_cube and found.typing == .texel_fetch) {
                self.diagnostics.report(args[0].offset, "a texture_cube is read by a direction, with `sample`; it has no texel at a place", .{});
                return .void;
            }
            const place: ast.Type = if (t == .texture_cube) .ivec2 else if (t.coordinate() == .vec3) .ivec3 else .ivec2;
            if (found.typing == .texel_fetch) {
                if (!self.coerce(args[1], place, types[1], "the texel's place")) return .void;
                if (!self.coerce(args[2], .int, types[2], "the level")) return .void;
                return .vec4;
            }
            if (!self.coerce(args[1], .int, types[1], "the level")) return .void;
            return place;
        },
        .matrix => {
            if (!types[0].isMatrix()) {
                self.diagnostics.report(args[0].offset, "`{t}` takes a matrix, and this is {s}", .{ builtin, types[0].glsl() });
                return .void;
            }
            return types[0];
        },
        .cross => {
            for (args, types) |arg, ty| {
                if (!self.coerce(arg, .vec3, ty, "an argument to `cross`")) return .void;
            }
            return .vec3;
        },
        .reduce, .uniform_width, .componentwise => {
            // The widest argument decides, and the rest have to reach it.
            var widest: ast.Type = .float;
            for (args, types) |arg, ty| {
                if (ty == .float or ty == .int) continue;
                if (!ty.isVector()) {
                    self.diagnostics.report(arg.offset, "`{t}` works on floats and vectors, and this is {s}", .{ builtin, ty.glsl() });
                    return .void;
                }
                if (widest != .float and ty != widest) {
                    self.diagnostics.report(arg.offset, "`{t}` was given both {s} and {s}", .{ builtin, widest.glsl(), ty.glsl() });
                    return .void;
                }
                widest = ty;
            }
            const wanted: ast.Type = switch (found.typing) {
                // Only `componentwise` lets a bare float stand in among
                // vectors; the others want every argument the same width.
                .componentwise => .float,
                else => widest,
            };
            for (args, types) |arg, ty| {
                if (ty == widest) continue;
                if (!self.coerce(arg, wanted, ty, "an argument")) return .void;
            }
            return if (found.typing == .reduce) .float else widest;
        },
    }
}

/// `vec3(x, y, z)`, `float(i)`, and the rest.
fn construct(self: *Sema, expr: *ast.Expr, ty: ast.Type) Error!ast.Type {
    const args = expr.kind.call.args;
    expr.kind.call.target = .{ .construct = ty };

    if (ty.isMatrix()) {
        for (args) |arg| _ = try self.expression(arg);
        self.diagnostics.report(expr.offset, "there is no matrix literal: GLSL builds one from columns and HLSL from rows, and this library will not pick one for you. Pass it in a uniform block.", .{});
        return .void;
    }
    if (ty.isTexture() or ty == .void) {
        for (args) |arg| _ = try self.expression(arg);
        self.diagnostics.report(expr.offset, "a {s} cannot be made out of anything", .{ty.glsl()});
        return .void;
    }

    var types = try self.arena.alloc(ast.Type, args.len);
    for (args, types) |arg, *at| at.* = try self.expression(arg);
    for (types) |at| if (at == .void) return .void;

    if (ty.isScalar()) {
        if (args.len != 1) {
            self.diagnostics.report(expr.offset, "`{s}` converts one value, and this passes {d}", .{ ty.glsl(), args.len });
            return .void;
        }
        if (!types[0].isScalar()) {
            self.diagnostics.report(args[0].offset, "`{s}` converts a scalar, and this is {s}", .{ ty.glsl(), types[0].glsl() });
            return .void;
        }
        return ty;
    }

    // A vector: one scalar fills it, a vector of another kind as wide is
    // converted lane by lane, or the parts add up to its width.
    const width = ty.components();
    const base = ty.scalar();
    if (args.len == 1 and types[0].isScalar()) {
        if (base == .float) {
            _ = self.coerce(args[0], .float, types[0], "this value");
        } else if (types[0] == .bool) {
            self.diagnostics.report(args[0].offset, "a bool is not a whole number; `{s}(b ? 1 : 0)` says which", .{ty.glsl()});
            return .void;
        } else _ = self.coerceQuietly(args[0], base, types[0]);
        return ty;
    }
    if (args.len == 1 and types[0].isAnyVector() and types[0].components() == width) return ty;

    var total: u32 = 0;
    for (args, types) |arg, at| {
        if (base == .float and at == .int) {
            _ = self.coerce(arg, .float, at, "this part");
            total += 1;
            continue;
        }
        if (at.isScalar()) {
            if (at == base or self.coerceQuietly(arg, base, at)) {
                total += 1;
                continue;
            }
            self.diagnostics.report(arg.offset, "a {s} is not part of a {s}; convert it: `{s}(x)`", .{ at.glsl(), ty.glsl(), base.glsl() });
            return .void;
        }
        if (!at.isAnyVector()) {
            self.diagnostics.report(arg.offset, "a {s} is not part of a vector", .{at.glsl()});
            return .void;
        }
        if (at.scalar() != base) {
            self.diagnostics.report(arg.offset, "a {s} is not part of a {s}; convert it first", .{ at.glsl(), ty.glsl() });
            return .void;
        }
        total += at.components();
    }
    if (total != width) {
        self.diagnostics.report(expr.offset, "`{s}` wants {d} components, and this gives {d}", .{ ty.glsl(), width, total });
        return .void;
    }
    return ty;
}

// -------------------------------------------------------------------------
// The rules of the operators
// -------------------------------------------------------------------------

fn binaryResult(self: *Sema, op: ast.BinaryOp, lhs: ast.Type, rhs: ast.Type, offset: u32) ?ast.Type {
    if (lhs == .void or rhs == .void) return null;

    if (op.isLogical()) {
        if (lhs != .bool or rhs != .bool) {
            self.diagnostics.report(offset, "`{s}` joins two bools, and these are {s} and {s}", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
            return null;
        }
        return .bool;
    }

    if (op.isComparison()) {
        // Scalars only. GLSL's `==` on two vectors is one bool and HLSL's is
        // a vector of them, and a library that emitted both from one line
        // would be handing back a different answer on each backend.
        if (!lhs.isScalar() or !rhs.isScalar()) {
            self.diagnostics.report(offset, "`{s}` compares two scalars; compare the components you mean", .{op.spelling()});
            return null;
        }
        if (lhs != rhs) {
            self.diagnostics.report(offset, "`{s}` compares two of the same, and these are {s} and {s}", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
            return null;
        }
        // Ordering is for numbers. Neither GLSL nor HLSL has a `<` on two
        // bools, and SPIR-V has no instruction for one.
        if (lhs == .bool and op != .equal and op != .not_equal) {
            self.diagnostics.report(offset, "`{s}` orders numbers, and these are bools; `==` and `!=` are the ones for bools", .{op.spelling()});
            return null;
        }
        return .bool;
    }

    // What only whole numbers have: the remainder, and their bits.
    if (op == .remainder or op.isBitwise()) {
        if (!lhs.isInteger() or !rhs.isInteger()) {
            if (op == .remainder) {
                self.diagnostics.report(offset, "`%` is for whole numbers; `mod` is the one for floats", .{});
            } else self.diagnostics.report(offset, "`{s}` works on the bits of whole numbers, and these are {s} and {s}", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
            return null;
        }
        return self.wholeResult(op, lhs, rhs, offset);
    }

    if (!lhs.isNumeric() or !rhs.isNumeric()) {
        self.diagnostics.report(offset, "`{s}` needs numbers, and these are {s} and {s}", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
        return null;
    }

    // Whole numbers among themselves; and a `uint` or a vector of whole
    // numbers never meets a float without being converted, as an `int` may.
    if (lhs.isInteger() and rhs.isInteger()) return self.wholeResult(op, lhs, rhs, offset);
    if ((lhs.isInteger() and lhs != .int) or (rhs.isInteger() and rhs != .int)) {
        self.diagnostics.report(offset, "`{s}` between {s} and {s}: convert the whole numbers to floats first", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
        return null;
    }

    if (lhs == rhs) {
        // Two matrices multiplied is a matrix product, not sixteen products.
        return lhs;
    }

    // A matrix against a vector, which is the whole point of having matrices.
    if (op == .multiply) {
        if (lhs.isMatrix() and rhs.isVector()) {
            if (lhs.dimension() != rhs.components()) {
                self.diagnostics.report(offset, "a {s} multiplies a {s}, not a {s}", .{
                    lhs.glsl(), ast.Type.vector(lhs.dimension()).?.glsl(), rhs.glsl(),
                });
                return null;
            }
            return rhs;
        }
        if (lhs.isVector() and rhs.isMatrix()) {
            if (rhs.dimension() != lhs.components()) {
                self.diagnostics.report(offset, "a {s} multiplies a {s}, not a {s}", .{
                    rhs.glsl(), ast.Type.vector(rhs.dimension()).?.glsl(), lhs.glsl(),
                });
                return null;
            }
            return lhs;
        }
    }

    // A whole number against a float is a float, whichever side it is on.
    // Both languages convert it quietly; what the result is called is not
    // up to whichever operand happened to come first.
    if (lhs == .int and rhs == .float) return .float;

    // Anything else against a lone number is that thing, componentwise.
    if (rhs == .float or rhs == .int) return lhs;
    if (lhs == .float or lhs == .int) return rhs;

    self.diagnostics.report(offset, "`{s}` is not defined between {s} and {s}", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
    return null;
}

/// Two whole numbers, or vectors of them, under `op`: of one kind - an `int`
/// and a `uint` do not mix - and the same width, or a vector and one of its
/// scalars, which goes to every lane. A shift moves a vector by a vector or
/// by one amount, and a scalar by a scalar.
fn wholeResult(self: *Sema, op: ast.BinaryOp, lhs: ast.Type, rhs: ast.Type, offset: u32) ?ast.Type {
    if (lhs.scalar() != rhs.scalar()) {
        self.diagnostics.report(offset, "`{s}` on {s} and {s}: an int and a uint do not mix; convert one", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
        return null;
    }
    if (lhs == rhs) return lhs;
    if (rhs.isScalar()) return lhs;
    if (lhs.isScalar() and !op.isShift()) return rhs;
    self.diagnostics.report(offset, "`{s}` is not defined between {s} and {s}", .{ op.spelling(), lhs.glsl(), rhs.glsl() });
    return null;
}

/// Make `expr` a `wanted`, or say why it cannot be.
fn coerce(self: *Sema, expr: *ast.Expr, wanted: ast.Type, actual: ast.Type, what: []const u8) bool {
    if (actual == .void) return false;
    if (self.coerceQuietly(expr, wanted, actual)) return true;
    self.diagnostics.report(expr.offset, "{s} is {s}, and a {s} was wanted", .{ what, actual.glsl(), wanted.glsl() });
    return false;
}

/// The one conversion this language does on its own: a whole number written
/// where a float belongs, or where a `uint` does. It happens to the literal
/// rather than around it, so `1` becomes `1.0` or `1u` in the emitted source
/// and no cast appears anywhere.
fn coerceQuietly(self: *Sema, expr: *ast.Expr, wanted: ast.Type, actual: ast.Type) bool {
    _ = self;
    if (actual == wanted) return true;
    if (actual != .int or expr.kind != .number) return false;
    const bytes = expr.kind.number.bytes;
    const hex = std.mem.startsWith(u8, bytes, "0x") or std.mem.startsWith(u8, bytes, "0X");
    if (wanted == .float and !hex) {
        expr.kind.number.is_float = true;
        expr.ty = .float;
        return true;
    }
    if (wanted == .uint) {
        expr.kind.number.is_unsigned = true;
        expr.ty = .uint;
        return true;
    }
    return false;
}
