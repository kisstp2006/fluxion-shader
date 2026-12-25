// SPDX-License-Identifier: MIT OR Apache-2.0

//! What an editor asks about a shader being written: its colours, what is
//! wrong with it, what it declares, what may be typed at the caret, what a
//! call takes and what a name is.
//!
//! A shader half written is what an editor has most of the time, so nothing
//! here stops at a source that does not read: the colours and the
//! declarations come from a scan that takes any bytes, and only the
//! mistakes need the compiler, which says them as data rather than to a log.
//! A declaration's doc is the `//` comment on the lines right above it.

const std = @import("std");
const fx_meta = @import("fx_meta.zig");
const Allocator = std.mem.Allocator;
const root = @import("root.zig");
const ast = @import("ast.zig");

/// A message as data, for an editor that marks where it is rather than
/// printing it: where it is, from one, and what it says.
pub const Problem = struct {
    offset: u32,
    line: u32,
    column: u32,
    message: []const u8,
};

// ---------------------------------------------------------------------------
// The words

pub const keywords = [_][]const u8{ "attribute", "varying", "uniform", "const", "private", "vertex", "fragment", "compute", "task", "mesh", "struct", "buffer", "readonly", "shared", "payload" };
pub const control = [_][]const u8{ "if", "else", "for", "while", "return", "discard" };
pub const constants = [_][]const u8{ "true", "false", "ray_first_hit", "ray_all_solid", "ray_all_candidates", "ray_skip_back", "ray_skip_front" };

/// Every type's name, `void` to `ray_query`.
pub const types = blk: {
    const fields = fx_meta.enumFields(@typeInfo(ast.Type).@"enum");
    var names: [fields.len][]const u8 = undefined;
    for (fields, 0..) |f, i| names[i] = f.name;
    break :blk names;
};

/// What each stage writes and reads of its own: `position` from the vertex
/// stage, `target` from the fragment stage, where a group's thread is, and a
/// mesh stage's primitives.
pub const outputs = [_]Word{
    .{ .name = "position", .detail = "vec4 position", .doc = "What the vertex stage writes: where the vertex is, in clip space." },
    .{ .name = "target", .detail = "vec4 target", .doc = "What the fragment stage writes: the pixel's colour. A pass that draws into more pictures takes `target1` to `target7` too." },
    .{ .name = "frag_depth", .detail = "float frag_depth", .doc = "What the fragment stage may write: its depth, instead of the one it was drawn at, which it holds until then." },
    .{ .name = "frag_coord", .detail = "vec2 frag_coord", .doc = "What the fragment stage reads: where it is on what is drawn into, in pixels, its centre on a half." },
    .{ .name = "front_facing", .detail = "bool front_facing", .doc = "What the fragment stage reads: whether its triangle shows its front." },
    .{ .name = "global_id", .detail = "uvec3 global_id", .doc = "What a compute, task or mesh stage reads: which thread this is of the whole dispatch, `group_id * size + local_id`." },
    .{ .name = "group_id", .detail = "uvec3 group_id", .doc = "What a compute, task or mesh stage reads: which group this thread is in." },
    .{ .name = "local_id", .detail = "uvec3 local_id", .doc = "What a compute, task or mesh stage reads: which thread this is in its group." },
    .{ .name = "local_index", .detail = "uint local_index", .doc = "What a compute, task or mesh stage reads: `local_id` as one number, x first." },
    .{ .name = "indices", .detail = "uvec3 indices[]", .doc = "What a mesh stage writes: each primitive's vertices, a uvec3 for a triangle and a uvec2 for a line." },
    .{ .name = "cull_primitive", .detail = "bool cull_primitive[]", .doc = "What a mesh stage may write: whether a primitive is left out." },
};

/// A word the language has, with what it is and what it does.
pub const Word = struct {
    name: []const u8,
    detail: []const u8,
    doc: []const u8,
};

/// What each builtin takes and does. Every `ast.Builtin` has one,
/// which a test makes sure of.
pub const builtin_docs = [_]struct { name: []const u8, params: []const u8, doc: []const u8 }{
    .{ .name = "sample", .params = "texture, uv", .doc = "The texture's colour at `uv`, from nought to one across and down - a vec3 inside a texture3d - filtered: a vec4." },
    .{ .name = "sample_level", .params = "texture, uv, level", .doc = "The texture's colour at `uv` - a vec3 inside a texture3d - from one level of its mipmaps, 0 the largest: a vec4. Needs no derivative, so it reads the same in any stage, loop or branch." },
    .{ .name = "sample_bias", .params = "texture, uv, bias", .doc = "The texture's colour at `uv`, filtered, from a level of its mipmaps `bias` finer (below nought) or coarser than the one it would be read from: a vec4. Only in the fragment stage." },
    .{ .name = "sample_compare", .params = "shadow, uv, depth", .doc = "How much of a texture2d_shadow around `uv` is farther than `depth`, nought to one: a shadow map's answer to whether a point is lit, filtered across neighbouring texels where the sampler is linear." },
    .{ .name = "texel_fetch", .params = "texture, at, level", .doc = "One texel, by its place in whole numbers and its level: no filter, no edge rule, what is there." },
    .{ .name = "texture_size", .params = "texture, level", .doc = "How many texels across a level is, in whole numbers; an ivec3 for a volume or layers." },
    .{ .name = "abs", .params = "x", .doc = "`x` without its sign, each component." },
    .{ .name = "floor", .params = "x", .doc = "The whole number at or below `x`, each component." },
    .{ .name = "ceil", .params = "x", .doc = "The whole number at or above `x`, each component." },
    .{ .name = "fract", .params = "x", .doc = "What `x` has after its point: `x - floor(x)`." },
    .{ .name = "sqrt", .params = "x", .doc = "The square root of `x`, each component." },
    .{ .name = "inversesqrt", .params = "x", .doc = "One over the square root of `x`, each component." },
    .{ .name = "sin", .params = "angle", .doc = "The sine of `angle`, in radians." },
    .{ .name = "cos", .params = "angle", .doc = "The cosine of `angle`, in radians." },
    .{ .name = "tan", .params = "angle", .doc = "The tangent of `angle`, in radians." },
    .{ .name = "asin", .params = "x", .doc = "The angle whose sine is `x`, in radians." },
    .{ .name = "acos", .params = "x", .doc = "The angle whose cosine is `x`, in radians." },
    .{ .name = "exp", .params = "x", .doc = "e to the power `x`." },
    .{ .name = "log", .params = "x", .doc = "The natural logarithm of `x`." },
    .{ .name = "exp2", .params = "x", .doc = "Two to the power `x`." },
    .{ .name = "log2", .params = "x", .doc = "The logarithm of `x` to base two." },
    .{ .name = "sign", .params = "x", .doc = "-1, 0 or 1, as `x` is below, at or above nought." },
    .{ .name = "normalize", .params = "v", .doc = "`v` made one long, pointing the same way." },
    .{ .name = "ddx", .params = "x", .doc = "How much `x` changes from this pixel to the next across. The fragment stage only." },
    .{ .name = "ddy", .params = "x", .doc = "How much `x` changes from this pixel to the next down. The fragment stage only." },
    .{ .name = "min", .params = "a, b", .doc = "The smaller of `a` and `b`, each component." },
    .{ .name = "max", .params = "a, b", .doc = "The larger of `a` and `b`, each component." },
    .{ .name = "pow", .params = "x, y", .doc = "`x` to the power `y`." },
    .{ .name = "step", .params = "edge, x", .doc = "0 where `x` is below `edge`, 1 where it is not." },
    .{ .name = "atan", .params = "y, x", .doc = "The angle whose tangent is `y` - or, given `x` too, the angle of the point `(x, y)` from the x axis - in radians." },
    .{ .name = "atan2", .params = "y, x", .doc = "The angle of the point `(x, y)` from the x axis, in radians." },
    .{ .name = "saturate", .params = "x", .doc = "`x`, kept between nought and one." },
    .{ .name = "mod", .params = "x, y", .doc = "What is left of `x` once whole `y`s are taken away: `x - y * floor(x / y)`." },
    .{ .name = "reflect", .params = "incident, normal", .doc = "`incident` bounced off a surface facing `normal`." },
    .{ .name = "clamp", .params = "x, low, high", .doc = "`x`, kept between `low` and `high`." },
    .{ .name = "mix", .params = "a, b, t", .doc = "From `a` to `b` by `t`: `a` at 0, `b` at 1." },
    .{ .name = "smoothstep", .params = "low, high, x", .doc = "0 below `low`, 1 above `high`, and a smooth curve between." },
    .{ .name = "length", .params = "v", .doc = "How long `v` is: a float." },
    .{ .name = "distance", .params = "a, b", .doc = "How far `a` is from `b`: a float." },
    .{ .name = "dot", .params = "a, b", .doc = "The dot product of `a` and `b`: a float." },
    .{ .name = "cross", .params = "a, b", .doc = "The cross product of two vec3s: a vec3." },
    .{ .name = "transpose", .params = "m", .doc = "The matrix `m` with its rows and columns swapped." },
    .{ .name = "buffer_length", .params = "buffer", .doc = "How many elements a buffer holds, as long as what is bound there: a uint." },
    .{ .name = "image_size", .params = "image", .doc = "How many texels across an image is: an ivec2, or an ivec3 for a volume or layers." },
    .{ .name = "atomic_add", .params = "place, value", .doc = "Adds `value` to an int or uint of a buffer, of shared memory or of an `r32ui` or `r32i` image, one thread at a time: what was there before." },
    .{ .name = "atomic_min", .params = "place, value", .doc = "The smaller of what is at `place` and `value`, kept there, one thread at a time: what was there before." },
    .{ .name = "atomic_max", .params = "place, value", .doc = "The larger of what is at `place` and `value`, kept there, one thread at a time: what was there before." },
    .{ .name = "atomic_and", .params = "place, value", .doc = "The bits of `place` and `value` both have, kept there, one thread at a time: what was there before." },
    .{ .name = "atomic_or", .params = "place, value", .doc = "The bits of `place` or `value`, kept there, one thread at a time: what was there before." },
    .{ .name = "atomic_xor", .params = "place, value", .doc = "The bits of `place` or `value` but not both, kept there, one thread at a time: what was there before." },
    .{ .name = "atomic_exchange", .params = "place, value", .doc = "`value` put at `place`, one thread at a time: what was there before." },
    .{ .name = "atomic_compare_exchange", .params = "place, compare, value", .doc = "`value` put at `place` if what is there is `compare`, one thread at a time: what was there before." },
    .{ .name = "group_barrier", .params = "", .doc = "Every thread of the group waits here, and sees what the others wrote to shared memory." },
    .{ .name = "device_barrier", .params = "", .doc = "Every thread of the group waits here, and sees what the others wrote to buffers and images." },
    .{ .name = "all_barrier", .params = "", .doc = "Every thread of the group waits here, and sees all the others wrote." },
    .{ .name = "set_mesh_outputs", .params = "vertices, primitives", .doc = "How many vertices and primitives a mesh stage's group writes, before it writes one. Once." },
    .{ .name = "dispatch_mesh", .params = "x, y, z", .doc = "How many groups of the mesh stage a task stage's group starts, handing each the payload. Last, and once." },
    .{ .name = "wave_lane_count", .params = "", .doc = "How many threads a wave is: a uint." },
    .{ .name = "wave_lane_index", .params = "", .doc = "Which thread of its wave this is: a uint." },
    .{ .name = "wave_is_first_lane", .params = "", .doc = "Whether this is the first thread of its wave still running." },
    .{ .name = "wave_any", .params = "condition", .doc = "Whether the condition holds for any thread of the wave." },
    .{ .name = "wave_all", .params = "condition", .doc = "Whether the condition holds for every thread of the wave." },
    .{ .name = "wave_ballot", .params = "condition", .doc = "A bit per thread of the wave, set where the condition holds: a uvec4." },
    .{ .name = "wave_count_bits", .params = "condition", .doc = "How many threads of the wave the condition holds for: a uint." },
    .{ .name = "wave_prefix_count_bits", .params = "condition", .doc = "How many threads of the wave before this one the condition holds for: a uint." },
    .{ .name = "wave_read_first", .params = "value", .doc = "`value` as the first thread of the wave has it." },
    .{ .name = "wave_read_lane", .params = "value, lane", .doc = "`value` as thread `lane` of the wave has it." },
    .{ .name = "wave_sum", .params = "value", .doc = "`value` added up over the wave." },
    .{ .name = "wave_product", .params = "value", .doc = "`value` multiplied over the wave." },
    .{ .name = "wave_min", .params = "value", .doc = "The smallest `value` of the wave." },
    .{ .name = "wave_max", .params = "value", .doc = "The largest `value` of the wave." },
    .{ .name = "wave_and", .params = "value", .doc = "The bits every thread of the wave has in `value`." },
    .{ .name = "wave_or", .params = "value", .doc = "The bits any thread of the wave has in `value`." },
    .{ .name = "wave_xor", .params = "value", .doc = "The bits an odd number of the wave's threads have in `value`." },
    .{ .name = "wave_prefix_sum", .params = "value", .doc = "`value` added up over the threads of the wave before this one." },
    .{ .name = "wave_prefix_product", .params = "value", .doc = "`value` multiplied over the threads of the wave before this one." },
    .{ .name = "ray_begin", .params = "ray, world, mask, origin, least, direction, most, words", .doc = "Starts a ray through a raytree, from `origin` along `direction`, meeting what is from `least` to `most` directions away and in an instance whose mask shares a bit with `mask`. `words` may be left out, or joined by `|`: `ray_first_hit` stops at the first hit kept, `ray_all_solid` and `ray_all_candidates` say what every triangle is, `ray_skip_back` and `ray_skip_front` pass through a side." },
    .{ .name = "ray_next", .params = "ray", .doc = "Takes the ray on to its next candidate - a triangle that is not solid, for the shader to judge - and whether there is one. The condition of a `while`, or a statement of its own where every triangle is solid. Solid triangles are kept on the way." },
    .{ .name = "ray_accept", .params = "ray", .doc = "Keeps the candidate as a hit, and so the nearest so far; a candidate not accepted is passed through. Inside `while (ray_next(ray))`." },
    .{ .name = "ray_met", .params = "ray", .doc = "Whether the ray has kept a hit: a bool, to ask once `ray_next` gives false. What is read of the hit is read only where this is true." },
    .{ .name = "ray_distance", .params = "ray", .doc = "How far along the ray its hit is, in lengths of its direction: a float." },
    .{ .name = "ray_instance", .params = "ray", .doc = "The number the program gave the instance the ray hit, 24 bits: a uint." },
    .{ .name = "ray_geometry", .params = "ray", .doc = "Which geometry of its instance the ray hit, by its place there: a uint." },
    .{ .name = "ray_triangle", .params = "ray", .doc = "Which triangle of its geometry the ray hit, by its place there: a uint." },
    .{ .name = "ray_corners", .params = "ray", .doc = "Where on its triangle the ray hit, as a vec2: how much of the second corner and of the third; the first has the rest, `1.0 - c.x - c.y`." },
    .{ .name = "ray_front", .params = "ray", .doc = "Whether the ray hit the front of its triangle: a bool." },
    .{ .name = "candidate_distance", .params = "ray", .doc = "How far along the ray the candidate is, in lengths of its direction: a float." },
    .{ .name = "candidate_instance", .params = "ray", .doc = "The number the program gave the candidate's instance, 24 bits: a uint." },
    .{ .name = "candidate_geometry", .params = "ray", .doc = "Which geometry of its instance the candidate is in, by its place there: a uint." },
    .{ .name = "candidate_triangle", .params = "ray", .doc = "Which triangle of its geometry the candidate is, by its place there: a uint." },
    .{ .name = "candidate_corners", .params = "ray", .doc = "Where on the candidate the ray is, as a vec2: how much of the second corner and of the third; the first has the rest, `1.0 - c.x - c.y`." },
    .{ .name = "candidate_front", .params = "ray", .doc = "Whether the candidate shows the ray its front: a bool." },
};

pub const type_docs = [_]Word{
    .{ .name = "void", .detail = "void", .doc = "Nothing: what a function that gives nothing back returns." },
    .{ .name = "bool", .detail = "bool", .doc = "`true` or `false`." },
    .{ .name = "int", .detail = "int", .doc = "A whole number." },
    .{ .name = "float", .detail = "float", .doc = "A number." },
    .{ .name = "vec2", .detail = "vec2", .doc = "Two floats: `x` and `y`, or `r` and `g`." },
    .{ .name = "vec3", .detail = "vec3", .doc = "Three floats: `x`, `y`, `z`, or `r`, `g`, `b`." },
    .{ .name = "vec4", .detail = "vec4", .doc = "Four floats: `x`, `y`, `z`, `w`, or `r`, `g`, `b`, `a`: a colour." },
    .{ .name = "mat2", .detail = "mat2", .doc = "A two by two matrix of floats." },
    .{ .name = "mat3", .detail = "mat3", .doc = "A three by three matrix of floats." },
    .{ .name = "mat4", .detail = "mat4", .doc = "A four by four matrix of floats: a transform." },
    .{ .name = "uint", .detail = "uint", .doc = "A whole number that is never negative, and its bits: `5u`, `0xFFu`." },
    .{ .name = "ivec2", .detail = "ivec2", .doc = "Two whole numbers: a texel's place on a picture, for `texel_fetch`." },
    .{ .name = "ivec3", .detail = "ivec3", .doc = "Three whole numbers." },
    .{ .name = "ivec4", .detail = "ivec4", .doc = "Four whole numbers." },
    .{ .name = "uvec2", .detail = "uvec2", .doc = "Two whole numbers that are never negative." },
    .{ .name = "uvec3", .detail = "uvec3", .doc = "Three whole numbers that are never negative." },
    .{ .name = "uvec4", .detail = "uvec4", .doc = "Four whole numbers that are never negative: four bytes of an attribute, read as they are." },
    .{ .name = "texture2d", .detail = "texture2d", .doc = "A picture, read with `sample` or `sample_level`. `texture2d pictures[];` is the table's textures, which a shader picks by index and samples with one of the table's samplers: `sample(texture2d(pictures[i], samplers[j]), uv)`." },
    .{ .name = "texture_cube", .detail = "texture_cube", .doc = "Six square pictures, a cube's faces, read by a direction from its middle with `sample`: a sky, a reflection." },
    .{ .name = "texture2d_shadow", .detail = "texture2d_shadow", .doc = "A depth picture, read by comparing with it: `sample_compare`. A shadow map." },
    .{ .name = "texture3d", .detail = "texture3d", .doc = "A volume - slices of a picture - read at a place inside it, from nought to one each way, with `sample` or `sample_level`." },
    .{ .name = "texture2d_array", .detail = "texture2d_array", .doc = "Layers of a picture, all of one size, read at a place on a picture and which layer, a `vec3`, with `sample`, `sample_level` or `sample_bias`." },
    .{ .name = "image2d", .detail = "image2d FORMAT NAME : SLOT;", .doc = "A picture written and read texel by texel, at an ivec2: `image2d rgba16f output : 0;`." },
    .{ .name = "image3d", .detail = "image3d FORMAT NAME : SLOT;", .doc = "A volume written and read texel by texel, at an ivec3." },
    .{ .name = "image2d_array", .detail = "image2d_array FORMAT NAME : SLOT;", .doc = "Layers of a picture written and read texel by texel, at an ivec3 whose z is the layer." },
    .{ .name = "sampler", .detail = "sampler NAME[];", .doc = "The table's samplers, apart from its textures: `texture2d(pictures[i], samplers[j])` is a texture of the table with one of them, to `sample`." },
    .{ .name = "raytree", .detail = "raytree NAME : SLOT;", .doc = "The triangles rays are followed through, a top level acceleration structure the program builds: `raytree world : 0;`." },
    .{ .name = "ray_query", .detail = "ray_query NAME;", .doc = "A ray being followed: a local of a compute or a fragment stage or of a function they call, started with `ray_begin` and never copied, passed or returned." },
};

pub const keyword_docs = [_]Word{
    .{ .name = "attribute", .detail = "attribute TYPE NAME : LOCATION;", .doc = "What each vertex brings with it, for the vertex stage. A location left out is the least that is free, as every slot is." },
    .{ .name = "varying", .detail = "varying TYPE NAME;", .doc = "What the vertex stage hands the fragment stage, blended across the triangle." },
    .{ .name = "uniform", .detail = "uniform NAME : SLOT { TYPE NAME; ... }", .doc = "A block of numbers the program sets for a whole draw. A field may say what it starts as: `float strength = 0.5;`." },
    .{ .name = "private", .detail = "private TYPE NAME;", .doc = "A value of one stage's run, one pixel's or one vertex's, that its functions read and write. What it holds before it is written is not said." },
    .{ .name = "const", .detail = "const TYPE NAME = VALUE;", .doc = "A value that never changes." },
    .{ .name = "vertex", .detail = "vertex { ... }", .doc = "The vertex stage: once for every vertex, writing `position`." },
    .{ .name = "fragment", .detail = "fragment { ... }", .doc = "The fragment stage: once for every pixel, writing `target`." },
    .{ .name = "compute", .detail = "compute(x, y, z) { ... }", .doc = "The compute stage: once for every thread of every group dispatched, groups of x by y by z threads. A shader of its own." },
    .{ .name = "task", .detail = "task(x, y, z) { ... }", .doc = "The task stage: groups of threads that decide how many groups of the mesh stage to start, with `dispatch_mesh`, and hand them the payload." },
    .{ .name = "mesh", .detail = "mesh(x, y, z) triangles(vertices, primitives) { ... }", .doc = "The mesh stage: groups of threads that write vertices and primitives - `triangles` or `lines` - for the fragment stage, instead of a vertex stage." },
    .{ .name = "struct", .detail = "struct NAME { TYPE NAME; ... }", .doc = "The element of a buffer, laid out under std430." },
    .{ .name = "buffer", .detail = "buffer TYPE NAME : SLOT;", .doc = "An array of values or structs, as long as what is bound there, that the shader reads and writes, at a storage slot of eight it shares with `readonly` buffers." },
    .{ .name = "readonly", .detail = "readonly buffer TYPE NAME : SLOT;", .doc = "A buffer the shader only reads, bound as storage at a slot of its own: a readonly and a writable buffer never share one." },
    .{ .name = "shared", .detail = "shared TYPE NAME[N];", .doc = "Memory every thread of a group reads and writes: `group_barrier` between." },
    .{ .name = "payload", .detail = "payload TYPE NAME;", .doc = "What a task stage writes and hands every group of the mesh stage it starts." },
    .{ .name = "if", .detail = "if (condition) { ... } else { ... }", .doc = "One way or the other." },
    .{ .name = "else", .detail = "else { ... }", .doc = "The other way." },
    .{ .name = "for", .detail = "for (int i = 0; i < n; i = i + 1) { ... }", .doc = "A loop with a counter." },
    .{ .name = "while", .detail = "while (condition) { ... }", .doc = "A loop, while the condition holds." },
    .{ .name = "return", .detail = "return VALUE;", .doc = "What a function gives back." },
    .{ .name = "discard", .detail = "discard;", .doc = "This pixel is not drawn at all. The fragment stage only." },
    .{ .name = "true", .detail = "bool", .doc = "Yes." },
    .{ .name = "false", .detail = "bool", .doc = "No." },
    .{ .name = "ray_first_hit", .detail = "ray_begin(..., ray_first_hit)", .doc = "The ray stops at the first hit it keeps, whichever is nearest: a shadow only asks whether there is one." },
    .{ .name = "ray_all_solid", .detail = "ray_begin(..., ray_all_solid)", .doc = "Every triangle is solid, however the raytree was built: none is a candidate." },
    .{ .name = "ray_all_candidates", .detail = "ray_begin(..., ray_all_candidates)", .doc = "Every triangle is a candidate, however the raytree was built: none is kept without `ray_accept`." },
    .{ .name = "ray_skip_back", .detail = "ray_begin(..., ray_skip_back)", .doc = "The ray passes through a triangle whose back it meets." },
    .{ .name = "ray_skip_front", .detail = "ray_begin(..., ray_skip_front)", .doc = "The ray passes through a triangle whose front it meets." },
};

/// Every word of the language's and how it is shown, so that a word is one
/// lookup rather than one a table; where two tables have a word, the first
/// of control, keywords, constants, types, builtins and outputs decides.
const language_words: std.StaticStringMap(TokenKind) = .initComptime(languageWords());

fn languageWords() []const struct { []const u8, TokenKind } {
    comptime {
        @setEvalBranchQuota(200_000);
        const Pair = struct { []const u8, TokenKind };
        var pairs: []const Pair = &.{};
        const tables = .{
            .{ control, TokenKind.control },
            .{ keywords, TokenKind.keyword },
            .{ constants, TokenKind.constant },
            .{ @typeInfo(ast.Type).@"enum".field_names, TokenKind.type },
            .{ @typeInfo(ast.Builtin).@"enum".field_names, TokenKind.builtin },
        };
        for (tables) |table| for (table[0]) |word| {
            if (!has(pairs, word)) pairs = pairs ++ .{Pair{ word, table[1] }};
        };
        for (outputs) |output| if (!has(pairs, output.name)) {
            pairs = pairs ++ .{Pair{ output.name, .output }};
        };
        const result = pairs[0..pairs.len].*;
        return &result;
    }
}

fn has(pairs: []const struct { []const u8, TokenKind }, word: []const u8) bool {
    for (pairs) |pair| if (std.mem.eql(u8, pair[0], word)) return true;
    return false;
}

fn docOf(table: []const Word, name: []const u8) ?Word {
    for (table) |w| if (std.mem.eql(u8, w.name, name)) return w;
    return null;
}

fn builtinDoc(name: []const u8) ?@TypeOf(builtin_docs[0]) {
    for (builtin_docs) |d| if (std.mem.eql(u8, d.name, name)) return d;
    return null;
}

// ---------------------------------------------------------------------------
// The scan

/// A piece of the source as the scan sees it: never an error, whatever the
/// bytes.
const Lexeme = struct {
    kind: enum { word, number, quoted, comment, punct },
    start: u32,
    end: u32,

    fn text(self: Lexeme, source: []const u8) []const u8 {
        return source[self.start..self.end];
    }
};

fn isWordStart(c: u8) bool {
    return std.ascii.isAlphabetic(c) or c == '_';
}

fn isWordChar(c: u8) bool {
    return std.ascii.isAlphanumeric(c) or c == '_';
}

fn scan(arena: Allocator, source: []const u8) Allocator.Error![]const Lexeme {
    var out: std.ArrayList(Lexeme) = .empty;
    var at: usize = 0;
    while (at < source.len) {
        const c = source[at];
        const start = at;
        if (std.ascii.isWhitespace(c)) {
            at += 1;
            continue;
        }
        if (std.mem.startsWith(u8, source[at..], "//")) {
            at = std.mem.findScalarPos(u8, source, at, '\n') orelse source.len;
            try out.append(arena, .{ .kind = .comment, .start = @intCast(start), .end = @intCast(at) });
        } else if (std.mem.startsWith(u8, source[at..], "/*")) {
            at = if (std.mem.findPos(u8, source, at + 2, "*/")) |close| close + 2 else source.len;
            try out.append(arena, .{ .kind = .comment, .start = @intCast(start), .end = @intCast(at) });
        } else if (isWordStart(c)) {
            while (at < source.len and isWordChar(source[at])) at += 1;
            try out.append(arena, .{ .kind = .word, .start = @intCast(start), .end = @intCast(at) });
        } else if (std.ascii.isDigit(c) or (c == '.' and at + 1 < source.len and std.ascii.isDigit(source[at + 1]))) {
            while (at < source.len) : (at += 1) {
                const d = source[at];
                if (std.ascii.isAlphanumeric(d) or d == '.') continue;
                if ((d == '-' or d == '+') and (source[at - 1] == 'e' or source[at - 1] == 'E')) continue;
                break;
            }
            try out.append(arena, .{ .kind = .number, .start = @intCast(start), .end = @intCast(at) });
        } else if (c == '"') {
            // To its end or, while it is being written, its line's.
            at += 1;
            while (at < source.len and source[at] != '"' and source[at] != '\n') at += if (source[at] == '\\' and at + 1 < source.len and source[at + 1] != '\n') 2 else 1;
            if (at < source.len and source[at] == '"') at += 1;
            try out.append(arena, .{ .kind = .quoted, .start = @intCast(start), .end = @intCast(at) });
        } else {
            at += 1;
            try out.append(arena, .{ .kind = .punct, .start = @intCast(start), .end = @intCast(at) });
        }
    }
    return out.items;
}

// ---------------------------------------------------------------------------
// Declarations

pub const DeclarationKind = enum { attribute, varying, block, field, texture, constant, function, parameter, variable };

pub const Declaration = struct {
    name: []const u8,
    kind: DeclarationKind,
    /// Its type's name, or a function's return type; empty for a block.
    type_name: []const u8,
    /// Where its name is.
    offset: u32,
    /// Where it may be named: the whole source, or the braces it is in.
    scope: [2]u32,
    /// The `//` lines right above it, without their slashes.
    doc: ?[]const u8 = null,
    /// A function's parameters, as written: `float x, vec2 y`.
    params: []const u8 = "",

    /// How it is shown: `uniform Look`, `varying vec2 UV`, `float mix2(float a)`.
    pub fn detail(self: Declaration, arena: Allocator) Allocator.Error![]const u8 {
        return switch (self.kind) {
            .block => arena.print("uniform {s}", .{self.name}),
            .attribute, .varying => arena.print("{s} {s} {s}", .{ @tagName(self.kind), self.type_name, self.name }),
            .constant => arena.print("const {s} {s}", .{ self.type_name, self.name }),
            .function => arena.print("{s} {s}({s})", .{ self.type_name, self.name, self.params }),
            else => arena.print("{s} {s}", .{ self.type_name, self.name }),
        };
    }

    fn visibleAt(self: Declaration, offset: u32) bool {
        if (offset < self.scope[0] or offset > self.scope[1]) return false;
        // A local is named after it is declared.
        return switch (self.kind) {
            .variable, .constant => self.scope[0] == 0 or self.offset < offset,
            else => true,
        };
    }
};

fn isType(word: []const u8) bool {
    return ast.Type.fromName(word) != null;
}

/// What the source declares, found by a scan that takes a source that does
/// not read.
fn declarations(arena: Allocator, source: []const u8, lexemes: []const Lexeme) Allocator.Error![]const Declaration {
    var out: std.ArrayList(Declaration) = .empty;
    // The braces open now: where each opened, and the declarations waiting
    // for it to close, whose scope ends there.
    const Open = struct { start: u32, first: usize, block: bool };
    var open: std.ArrayList(Open) = .empty;
    const whole: [2]u32 = .{ 0, @intCast(source.len) };
    // A function's parameters take the scope of the body that follows.
    var params_from: ?usize = null;
    var in_block = false;

    var i: usize = 0;
    while (i < lexemes.len) : (i += 1) {
        const l = lexemes[i];
        if (l.kind == .comment) continue;
        const word = l.text(source);
        if (l.kind == .punct) {
            switch (word[0]) {
                '{' => {
                    const block = in_block;
                    in_block = false;
                    try open.append(arena, .{ .start = l.start, .first = params_from orelse out.items.len, .block = block });
                    params_from = null;
                },
                '}' => if (open.pop()) |o| {
                    if (!o.block) for (out.items[o.first..]) |*d| {
                        if (d.scope[1] == std.math.maxInt(u32)) d.scope[1] = l.end;
                    };
                },
                ';' => params_from = null,
                else => {},
            }
            continue;
        }
        if (l.kind != .word) continue;
        const depth = open.items.len;
        const next = nextSolid(lexemes, i + 1);
        const scope: [2]u32 = if (depth == 0) whole else .{ open.items[depth - 1].start, std.math.maxInt(u32) };

        if (std.mem.eql(u8, word, "uniform")) {
            if (nameAt(source, lexemes, next)) |n| {
                try out.append(arena, .{ .name = n.text, .kind = .block, .type_name = "", .offset = n.offset, .scope = whole, .doc = docAbove(arena, source, lexemes, i) });
                in_block = true;
            }
            continue;
        }
        const kind: ?DeclarationKind = if (std.mem.eql(u8, word, "attribute")) .attribute else if (std.mem.eql(u8, word, "varying")) .varying else if (std.mem.eql(u8, word, "const")) .constant else null;
        if (kind) |k| {
            // `attribute vec2 NAME`, `const float NAME`.
            if (typeAt(source, lexemes, next)) |_| if (nameAt(source, lexemes, nextSolid(lexemes, next + 1))) |n| {
                try out.append(arena, .{ .name = n.text, .kind = k, .type_name = lexemes[next].text(source), .offset = n.offset, .scope = scope, .doc = docAbove(arena, source, lexemes, i) });
                i = n.index;
            };
            continue;
        }
        if (!isType(word)) continue;
        // `TYPE NAME`: a field, a texture, a function, a parameter or a variable.
        const n = nameAt(source, lexemes, next) orelse continue;
        const after = nextSolid(lexemes, n.index + 1);
        const after_text = if (after < lexemes.len) lexemes[after].text(source) else "";
        const in_uniform = depth > 0 and open.items[depth - 1].block;
        const in_params = params_from != null and depth == 0;
        var decl: Declaration = .{ .name = n.text, .kind = .variable, .type_name = word, .offset = n.offset, .scope = scope, .doc = docAbove(arena, source, lexemes, i) };
        if (in_uniform) {
            decl.kind = .field;
            decl.scope = whole;
        } else if ((std.mem.eql(u8, word, "texture2d") or std.mem.eql(u8, word, "texture2d_shadow") or std.mem.eql(u8, word, "texture3d") or std.mem.eql(u8, word, "texture2d_array") or std.mem.eql(u8, word, "texture_cube")) and depth == 0) {
            decl.kind = .texture;
        } else if (depth == 0 and !in_params and std.mem.eql(u8, after_text, "(")) {
            decl.kind = .function;
            const close = matching(source, lexemes, after) orelse lexemes.len;
            if (close < lexemes.len) decl.params = std.mem.trim(u8, source[lexemes[after].end..lexemes[close].start], " \t\r\n");
            try out.append(arena, decl);
            // Its parameters are next, and share the body's scope.
            params_from = out.items.len;
            i = after;
            continue;
        } else if (in_params) {
            decl.kind = .parameter;
            decl.scope = .{ l.start, std.math.maxInt(u32) };
        }
        try out.append(arena, decl);
        i = n.index;
    }
    // What never closed reaches the end.
    for (out.items) |*d| if (d.scope[1] == std.math.maxInt(u32)) {
        d.scope[1] = @intCast(source.len);
    };
    return out.items;
}

fn nextSolid(lexemes: []const Lexeme, from: usize) usize {
    var at = from;
    while (at < lexemes.len and lexemes[at].kind == .comment) at += 1;
    return at;
}

fn typeAt(source: []const u8, lexemes: []const Lexeme, at: usize) ?void {
    if (at >= lexemes.len or lexemes[at].kind != .word or !isType(lexemes[at].text(source))) return null;
}

/// A name the source declares at `at`: a word that is not one of the
/// language's.
fn nameAt(source: []const u8, lexemes: []const Lexeme, at: usize) ?struct { text: []const u8, offset: u32, index: usize } {
    if (at >= lexemes.len or lexemes[at].kind != .word) return null;
    const word = lexemes[at].text(source);
    if (language_words.get(word)) |kind| switch (kind) {
        .type, .keyword, .control, .constant => return null,
        else => {},
    };
    return .{ .text = word, .offset = lexemes[at].start, .index = at };
}

/// The closing parenthesis of the one at `at`.
fn matching(source: []const u8, lexemes: []const Lexeme, at: usize) ?usize {
    var depth: usize = 0;
    var i = at;
    while (i < lexemes.len) : (i += 1) {
        if (lexemes[i].kind != .punct) continue;
        switch (lexemes[i].text(source)[0]) {
            '(' => depth += 1,
            ')' => {
                depth -= 1;
                if (depth == 0) return i;
            },
            '{', ';' => return null,
            else => {},
        }
    }
    return null;
}

/// Where a declaration's hints start, `[[range(0, 1)]]`, if it has any.
fn beforeHints(source: []const u8, lexemes: []const Lexeme, index: usize) usize {
    var at = index;
    while (at > 0 and std.mem.eql(u8, lexemes[at - 1].text(source), "]")) {
        var open = at - 1;
        while (open > 0 and !std.mem.eql(u8, lexemes[open].text(source), "[")) open -= 1;
        if (open == 0 or !std.mem.eql(u8, lexemes[open - 1].text(source), "[")) return at;
        at = open - 1;
    }
    return at;
}

/// The `//` comments on the lines right above the declaration at `declared`,
/// or above its hints, their slashes taken off, as one text.
fn docAbove(arena: Allocator, source: []const u8, lexemes: []const Lexeme, declared: usize) ?[]const u8 {
    const index = beforeHints(source, lexemes, declared);
    var first = index;
    var line_start = lineStart(source, lexemes[index].start);
    while (first > 0) {
        const prev = lexemes[first - 1];
        if (prev.kind != .comment or !std.mem.startsWith(u8, prev.text(source), "//")) break;
        // On the line just above, alone on it.
        if (prev.end + 1 != line_start and !(prev.end + 2 == line_start and source[prev.end] == '\r')) break;
        const own = lineStart(source, prev.start);
        if (std.mem.trim(u8, source[own..prev.start], " \t").len != 0) break;
        first -= 1;
        line_start = own;
    }
    if (first == index) return null;
    var out: std.ArrayList(u8) = .empty;
    for (lexemes[first..index]) |c| {
        var line = c.text(source);
        while (line.len > 0 and line[0] == '/') line = line[1..];
        line = std.mem.trim(u8, line, " \t\r");
        if (out.items.len > 0) out.append(arena, ' ') catch return null;
        out.appendSlice(arena, line) catch return null;
    }
    return out.items;
}

fn lineStart(source: []const u8, offset: u32) u32 {
    const at = @min(offset, source.len);
    return if (std.mem.findScalarLast(u8, source[0..at], '\n')) |nl| @intCast(nl + 1) else 0;
}

/// The declaration a name at `offset` means: the innermost one it can see.
pub fn declarationOf(decls: []const Declaration, name: []const u8, offset: u32) ?Declaration {
    var best: ?Declaration = null;
    for (decls) |d| {
        if (!std.mem.eql(u8, d.name, name) or !d.visibleAt(offset)) continue;
        if (best == null or d.scope[0] >= best.?.scope[0]) best = d;
    }
    return best;
}

// ---------------------------------------------------------------------------
// The analysis

pub const TokenKind = enum { keyword, control, type, builtin, constant, number, comment, output, block, field, texture, function, parameter, variable, varying, attribute };

pub const Token = struct { start: u32, len: u32, kind: TokenKind };

pub const Analysis = struct {
    tokens: []const Token,
    declarations: []const Declaration,
    problems: []const Problem,
};

/// Everything said of `source`: its colours, what it declares, and what is
/// wrong with it. What comes back is in `arena`; `gpa` is for the compiler's
/// own work.
pub fn analyze(gpa: Allocator, arena: Allocator, source: []const u8) Allocator.Error!Analysis {
    const lexemes = try scan(arena, source);
    const decls = try declarations(arena, source, lexemes);
    return .{
        .tokens = try tokensOf(arena, source, lexemes, decls),
        .declarations = decls,
        .problems = try check(gpa, arena, source),
    };
}

/// What is wrong with `source`, as the compiler says it.
pub fn check(gpa: Allocator, arena: Allocator, source: []const u8) Allocator.Error![]const Problem {
    return root.problems(gpa, arena, source);
}

fn tokensOf(arena: Allocator, source: []const u8, lexemes: []const Lexeme, decls: []const Declaration) Allocator.Error![]const Token {
    var out: std.ArrayList(Token) = .empty;
    for (lexemes) |l| {
        const kind: TokenKind = switch (l.kind) {
            .comment => .comment,
            .number => .number,
            .quoted => .constant,
            .punct => continue,
            .word => kindOfWord(source, l, decls) orelse continue,
        };
        try out.append(arena, .{ .start = l.start, .len = l.end - l.start, .kind = kind });
    }
    return out.items;
}

fn kindOfWord(source: []const u8, l: Lexeme, decls: []const Declaration) ?TokenKind {
    const word = l.text(source);
    if (language_words.get(word)) |kind| return kind;
    const d = declarationOf(decls, word, l.start) orelse return null;
    return switch (d.kind) {
        .attribute => .attribute,
        .varying => .varying,
        .block => .block,
        .field => .field,
        .texture => .texture,
        .constant => .constant,
        .function => .function,
        .parameter => .parameter,
        .variable => .variable,
    };
}

// ---------------------------------------------------------------------------
// Completion, signatures and hovers

pub const ItemKind = enum { keyword, type, builtin, output, block, field, texture, constant, function, parameter, variable, varying, attribute, swizzle };

pub const Item = struct {
    label: []const u8,
    kind: ItemKind,
    detail: []const u8 = "",
    doc: ?[]const u8 = null,
    /// Offered first when lower: what the caret's braces declare, then the
    /// source's own, then what the language has.
    rank: u8 = 0,
};

pub const Completions = struct {
    items: []const Item,
    /// The word at the caret, which a completion replaces.
    start: u32,
    end: u32,
};

const swizzles = [_][]const u8{ "x", "y", "z", "w", "xy", "xyz", "r", "g", "b", "a", "rgb", "rgba" };

/// What may be typed at `offset`: nothing in a comment, a component after a
/// `.`, and otherwise what the caret can see and what the language has.
pub fn complete(arena: Allocator, source: []const u8, offset: u32, analysis: *const Analysis) Allocator.Error!?Completions {
    const at = @min(offset, source.len);
    if (inComment(source, at)) return null;
    var start = at;
    while (start > 0 and isWordChar(source[start - 1])) start -= 1;
    var end = at;
    while (end < source.len and isWordChar(source[end])) end += 1;
    var items: std.ArrayList(Item) = .empty;

    if (start > 0 and source[start - 1] == '.') {
        for (swizzles) |s| try items.append(arena, .{ .label = s, .kind = .swizzle, .detail = "component" });
        return .{ .items = items.items, .start = @intCast(start), .end = @intCast(end) };
    }
    if (start > 0 and std.ascii.isDigit(source[start - 1])) return null;

    for (analysis.declarations) |d| {
        if (!d.visibleAt(@intCast(at)) or d.offset == start) continue;
        const local = d.scope[0] != 0;
        try items.append(arena, .{
            .label = d.name,
            .kind = itemKindOf(d.kind),
            .detail = try d.detail(arena),
            .doc = d.doc,
            .rank = if (local) 0 else 1,
        });
    }
    for (builtin_docs) |b| try items.append(arena, .{
        .label = b.name,
        .kind = .builtin,
        .detail = try arena.print("{s}({s})", .{ b.name, b.params }),
        .doc = b.doc,
        .rank = 2,
    });
    for (outputs) |o| try items.append(arena, .{ .label = o.name, .kind = .output, .detail = o.detail, .doc = o.doc, .rank = 2 });
    for (type_docs) |t| try items.append(arena, .{ .label = t.name, .kind = .type, .detail = t.detail, .doc = t.doc, .rank = 3 });
    for (keyword_docs) |k| try items.append(arena, .{ .label = k.name, .kind = .keyword, .detail = k.detail, .doc = k.doc, .rank = 4 });
    return .{ .items = items.items, .start = @intCast(start), .end = @intCast(end) };
}

fn itemKindOf(kind: DeclarationKind) ItemKind {
    return switch (kind) {
        .attribute => .attribute,
        .varying => .varying,
        .block => .block,
        .field => .field,
        .texture => .texture,
        .constant => .constant,
        .function => .function,
        .parameter => .parameter,
        .variable => .variable,
    };
}

fn inComment(source: []const u8, at: usize) bool {
    const line = source[lineStart(source, @intCast(at))..at];
    if (std.mem.find(u8, line, "//") != null) return true;
    const opened = std.mem.findLast(u8, source[0..at], "/*") orelse return false;
    return std.mem.findPos(u8, source[0..at], opened, "*/") == null;
}

pub const Signature = struct {
    /// `mix(a, b, t)`.
    label: []const u8,
    /// Where each parameter is in `label`.
    params: []const [2]u32,
    /// The one the caret is at.
    active: u32,
    doc: ?[]const u8 = null,
};

/// The call whose parentheses `offset` is in: a builtin's, or a function's
/// the source declares.
pub fn signature(arena: Allocator, source: []const u8, offset: u32, analysis: *const Analysis) Allocator.Error!?Signature {
    var depth: usize = 0;
    var commas: u32 = 0;
    var at = @min(offset, source.len);
    const open = while (at > 0) {
        at -= 1;
        switch (source[at]) {
            ')' => depth += 1,
            '(' => if (depth == 0) break at else {
                depth -= 1;
            },
            ',' => if (depth == 0) {
                commas += 1;
            },
            ';', '{', '}' => return null,
            else => {},
        }
    } else return null;
    var name_end = open;
    while (name_end > 0 and source[name_end - 1] == ' ') name_end -= 1;
    var name_start = name_end;
    while (name_start > 0 and isWordChar(source[name_start - 1])) name_start -= 1;
    const name = source[name_start..name_end];
    if (name.len == 0) return null;

    var params_text: []const u8 = "";
    var doc: ?[]const u8 = null;
    if (builtinDoc(name)) |b| {
        params_text = b.params;
        doc = b.doc;
    } else if (declarationOf(analysis.declarations, name, @intCast(open))) |d| {
        if (d.kind != .function) return null;
        params_text = d.params;
        doc = d.doc;
    } else return null;

    const label = try arena.print("{s}({s})", .{ name, params_text });
    var spans: std.ArrayList([2]u32) = .empty;
    var from: u32 = @intCast(name.len + 1);
    var rest = params_text;
    while (rest.len > 0) {
        const comma = std.mem.find(u8, rest, ", ") orelse rest.len;
        try spans.append(arena, .{ from, from + @as(u32, @intCast(comma)) });
        if (comma == rest.len) break;
        from += @intCast(comma + 2);
        rest = rest[comma + 2 ..];
    }
    return .{ .label = label, .params = spans.items, .active = commas, .doc = doc };
}

pub const Hover = struct {
    start: u32,
    end: u32,
    code: []const u8,
    doc: ?[]const u8 = null,
};

/// What the word at `offset` is.
pub fn hover(arena: Allocator, source: []const u8, offset: u32, analysis: *const Analysis) Allocator.Error!?Hover {
    const at = @min(offset, source.len);
    if (inComment(source, at)) return null;
    var start = at;
    while (start > 0 and isWordChar(source[start - 1])) start -= 1;
    var end = at;
    while (end < source.len and isWordChar(source[end])) end += 1;
    if (start == end or !isWordStart(source[start])) return null;
    const word = source[start..end];
    const span: [2]u32 = .{ @intCast(start), @intCast(end) };
    if (builtinDoc(word)) |b| return .{ .start = span[0], .end = span[1], .code = try arena.print("{s}({s})", .{ b.name, b.params }), .doc = b.doc };
    if (docOf(&type_docs, word) orelse docOf(&keyword_docs, word) orelse docOf(&outputs, word)) |w| {
        return .{ .start = span[0], .end = span[1], .code = w.detail, .doc = w.doc };
    }
    const d = declarationOf(analysis.declarations, word, @intCast(start)) orelse return null;
    return .{ .start = span[0], .end = span[1], .code = try d.detail(arena), .doc = d.doc };
}

// ---------------------------------------------------------------------------
// Tests

const testing = std.testing;

const example =
    \\// What a Material gives it.
    \\uniform Look : 1 {
    \\    // How much of the tint.
    \\    float strength = 0.5;
    \\    vec4 tint;
    \\}
    \\texture2d picture : 0;
    \\varying vec2 uv;
    \\attribute vec2 corner : 0;
    \\
    \\// Brighter by `amount`.
    \\vec4 brighten(vec4 colour, float amount) {
    \\    return colour * amount;
    \\}
    \\
    \\vertex {
    \\    uv = corner;
    \\    position = vec4(corner, 0.0, 1.0);
    \\}
    \\
    \\fragment {
    \\    vec4 seen = sample(picture, uv); /* a comment */
    \\    target = mix(seen, brighten(seen, 2.0), strength);
    \\}
;

test "every builtin has what it takes and what it does" {
    const names = comptime fx_meta.enumFields(@typeInfo(ast.Builtin).@"enum");
    inline for (names) |field| {
        if (builtinDoc(field.name) == null) {
            std.debug.print("no doc for the builtin `{s}`\n", .{field.name});
            return error.TestExpectedEqual;
        }
    }
    try testing.expectEqual(names.len, builtin_docs.len);
    try testing.expectEqual(fx_meta.enumFields(@typeInfo(ast.Type).@"enum").len, type_docs.len);
}

test "what a source declares is found, with its scope and the doc above it" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const a = try analyze(testing.allocator, arena.allocator(), example);
    try testing.expectEqual(@as(usize, 0), a.problems.len);
    const want = [_]struct { []const u8, DeclarationKind }{
        .{ "Look", .block },
        .{ "strength", .field },
        .{ "tint", .field },
        .{ "picture", .texture },
        .{ "uv", .varying },
        .{ "corner", .attribute },
        .{ "brighten", .function },
        .{ "colour", .parameter },
        .{ "amount", .parameter },
        .{ "seen", .variable },
    };
    try testing.expectEqual(want.len, a.declarations.len);
    for (want, a.declarations) |w, d| {
        try testing.expectEqualStrings(w[0], d.name);
        try testing.expectEqual(w[1], d.kind);
    }
    try testing.expectEqualStrings("What a Material gives it.", a.declarations[0].doc.?);
    try testing.expectEqualStrings("How much of the tint.", a.declarations[1].doc.?);
    try testing.expectEqualStrings("vec4 colour, float amount", a.declarations[6].params);
    // A parameter is seen in its function's body and not in the fragment stage.
    const in_body: u32 = @intCast(std.mem.find(u8, example, "colour * amount").?);
    const in_stage: u32 = @intCast(std.mem.find(u8, example, "target").?);
    try testing.expect(declarationOf(a.declarations, "amount", in_body) != null);
    try testing.expect(declarationOf(a.declarations, "amount", in_stage) == null);
}

test "the doc of what has hints is the comment above them, and a text in quotes is one piece" {
    var arena_state: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena_state.deinit();
    const analysis = try analyze(testing.allocator, arena_state.allocator(),
        \\uniform Look {
        \\    // How rough it is.
        \\    [[range(0, 1), name("a // b")]]
        \\    float roughness;
        \\}
    );
    try testing.expectEqualStrings("How rough it is.", analysis.declarations[1].doc.?);
    var quoted: usize = 0;
    for (analysis.tokens) |token| {
        if (token.len == 8 and token.kind == .constant) quoted += 1;
    }
    try testing.expectEqual(@as(usize, 1), quoted);
}

test "names are coloured by what they are, and the comments are kept" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const a = try analyze(testing.allocator, arena.allocator(), example);
    const Want = struct { []const u8, TokenKind };
    for ([_]Want{
        .{ "uniform", .keyword },
        .{ "float", .type },
        .{ "return", .control },
        .{ "sample", .builtin },
        .{ "target", .output },
        .{ "strength);", .field },
        .{ "picture, uv", .texture },
        .{ "uv);", .varying },
        .{ "brighten(seen", .function },
        .{ "/* a comment */", .comment },
        .{ "2.0", .number },
    }) |w| {
        const at: u32 = @intCast(std.mem.findLast(u8, example, w[0]).?);
        const found = for (a.tokens) |t| {
            if (t.start == at) break t;
        } else return error.TestExpectedEqual;
        try testing.expectEqual(w[1], found.kind);
    }
}

test "a raytree and a ray are declared, and their words are coloured" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const source =
        \\// The world.
        \\raytree world : 0;
        \\compute(8) {
        \\    ray_query ray;
        \\    ray_begin(ray, world, 1u, vec3(0.0), 0.0, vec3(1.0), 9.0, ray_all_solid);
        \\    ray_next(ray);
        \\}
    ;
    const a = try analyze(testing.allocator, arena.allocator(), source);
    try testing.expectEqual(@as(usize, 0), a.problems.len);
    try testing.expectEqual(@as(usize, 2), a.declarations.len);
    try testing.expectEqualStrings("world", a.declarations[0].name);
    try testing.expectEqualStrings("The world.", a.declarations[0].doc.?);
    try testing.expectEqualStrings("ray", a.declarations[1].name);
    const Want = struct { []const u8, TokenKind };
    for ([_]Want{ .{ "raytree", .type }, .{ "ray_query", .type }, .{ "ray_begin", .builtin }, .{ "ray_all_solid", .constant }, .{ "world,", .variable } }) |w| {
        const at: u32 = @intCast(std.mem.find(u8, source, w[0]).?);
        const found = for (a.tokens) |t| {
            if (t.start == at) break t;
        } else return error.TestExpectedEqual;
        try testing.expectEqual(w[1], found.kind);
    }
}

test "a source that does not read is still coloured, and what is wrong is said where it is" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const source = "fragment {\n    target = vec4(1.0, 0.0, 0.0, 1.0) +;\n}\n";
    const a = try analyze(testing.allocator, arena.allocator(), source);
    try testing.expect(a.problems.len >= 1);
    try testing.expectEqual(@as(u32, 2), a.problems[0].line);
    try testing.expect(a.tokens.len > 0);

    const unclosed = "fragment {\n    /* never closed";
    const b = try analyze(testing.allocator, arena.allocator(), unclosed);
    try testing.expectEqual(@as(u32, 2), b.problems[0].line);
    try testing.expectEqual(TokenKind.comment, b.tokens[b.tokens.len - 1].kind);
}

test "completions offer what the caret can see, and components after a point" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const a = try analyze(testing.allocator, arena.allocator(), example);
    const in_stage: u32 = @intCast(std.mem.find(u8, example, "target =").?);
    const found = (try complete(arena.allocator(), example, in_stage + 2, &a)).?;
    try testing.expectEqual(in_stage, found.start);
    var labels: std.ArrayList([]const u8) = .empty;
    for (found.items) |item| try labels.append(arena.allocator(), item.label);
    for ([_][]const u8{ "seen", "strength", "brighten", "mix", "vec4", "target", "discard" }) |want| {
        for (labels.items) |l| {
            if (std.mem.eql(u8, l, want)) break;
        } else return error.TestExpectedEqual;
    }
    for (labels.items) |l| try testing.expect(!std.mem.eql(u8, l, "amount"));

    const dot: u32 = @intCast(std.mem.find(u8, example, "uv)").? + 2);
    const source = try std.mem.concat(arena.allocator(), u8, &.{ example[0..dot], ".", example[dot..] });
    const parts = (try complete(arena.allocator(), source, dot + 1, &a)).?;
    try testing.expectEqual(ItemKind.swizzle, parts.items[0].kind);
    try testing.expect((try complete(arena.allocator(), example, 5, &a)) == null);
}

test "a call's signature marks the argument the caret is at, and a hover says what a name is" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const a = try analyze(testing.allocator, arena.allocator(), example);
    const second: u32 = @intCast(std.mem.find(u8, example, "brighten(seen, 2.0)").? + 15);
    const inner = (try signature(arena.allocator(), example, second, &a)).?;
    try testing.expectEqualStrings("brighten(vec4 colour, float amount)", inner.label);
    try testing.expectEqual(@as(u32, 1), inner.active);
    try testing.expectEqualStrings("float amount", inner.label[inner.params[1][0]..inner.params[1][1]]);
    const third: u32 = @intCast(std.mem.find(u8, example, "strength);").?);
    const outer = (try signature(arena.allocator(), example, third, &a)).?;
    try testing.expectEqualStrings("mix(a, b, t)", outer.label);
    try testing.expectEqual(@as(u32, 2), outer.active);

    const on_field: u32 = @intCast(std.mem.findLast(u8, example, "strength").? + 2);
    const shown = (try hover(arena.allocator(), example, on_field, &a)).?;
    try testing.expectEqualStrings("float strength", shown.code);
    try testing.expectEqualStrings("How much of the tint.", shown.doc.?);
    const on_builtin: u32 = @intCast(std.mem.find(u8, example, "mix").? + 1);
    try testing.expectEqualStrings("mix(a, b, t)", (try hover(arena.allocator(), example, on_builtin, &a)).?.code);
}
