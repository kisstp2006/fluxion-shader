// SPDX-License-Identifier: MIT OR Apache-2.0

//! One source in, three languages out, checked line by line.
//!
//! The emitters have no tests of their own, because what they produce is only
//! worth checking whole: a `mul` in the right place is not evidence unless
//! the `*` beside it is in the right place too. So these compile small
//! shaders and read what came out.
//!
//! Whether a driver accepts it is a different question, and only a driver can
//! answer it. That test lives in the examples, where there is a real HLSL
//! compiler and a real OpenGL context to ask.

const std = @import("std");
const testing = std.testing;

const shader = @import("root.zig");
const toolchain = @import("toolchain.zig");
const Module = shader.Module;
const glsl = shader.glsl;

/// Compile, or print what went wrong and fail.
///
/// Every shader this file compiles is also held to the SPIR-V target and to
/// whichever validators are installed (`toolchain.zig`): the same source, the
/// same tree, asked of the two things that read what is written - `spirv-val`
/// for the words, and `dxc` for the HLSL. A shader is asked about once
/// however many tests build it, and on a machine with none of the tools this
/// is the structural check and nothing more.
fn build(source: []const u8) !Module {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = shader.compile(testing.allocator, source, &log.writer) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
    errdefer module.deinit();
    try toolchain.checkShader(testing.allocator, "a shader compile_test.zig builds", source, true, .{});
    return module;
}

/// Compile something that should not, and check what it complained about.
fn expectRefused(source: []const u8, wanted: []const u8) !void {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    if (shader.compile(testing.allocator, source, &log.writer)) |*compiled| {
        var mutable = compiled.*;
        mutable.deinit();
        std.debug.print("\nexpected a complaint about `{s}`, got a shader\n", .{wanted});
        return error.TestUnexpectedResult;
    } else |err| {
        try testing.expectEqual(shader.Error.CompileFailed, err);
        if (std.mem.find(u8, log.written(), wanted) == null) {
            std.debug.print("\nexpected `{s}` in:\n{s}\n", .{ wanted, log.written() });
            return error.TestUnexpectedResult;
        }
    }
}

fn expectContains(haystack: []const u8, needle: []const u8) !void {
    if (std.mem.find(u8, haystack, needle) == null) {
        std.debug.print("\nexpected `{s}` in:\n{s}\n", .{ needle, haystack });
        return error.TestUnexpectedResult;
    }
}

fn expectMissing(haystack: []const u8, needle: []const u8) !void {
    if (std.mem.find(u8, haystack, needle) != null) {
        std.debug.print("\ndid not expect `{s}` in:\n{s}\n", .{ needle, haystack });
        return error.TestUnexpectedResult;
    }
}

/// The shader the sprite example draws with, which is the one this library
/// exists for: an instanced quad, a texture, and a matrix from a block.
const sprites =
    \\attribute vec2 corner : 0;
    \\attribute vec4 placement : 1;
    \\attribute vec4 tint : 2;
    \\
    \\varying vec2 uv;
    \\varying vec4 colour;
    \\
    \\uniform Frame : 0 {
    \\    mat4 projection;
    \\}
    \\
    \\texture2d atlas : 0;
    \\
    \\vertex {
    \\    vec2 world = placement.xy + corner * placement.zw;
    \\    uv = corner;
    \\    colour = tint;
    \\    position = projection * vec4(world, 0.0, 1.0);
    \\}
    \\
    \\fragment {
    \\    target = sample(atlas, uv) * colour;
    \\}
;

test "the sprite shader, as GLSL" {
    var module = try build(sprites);
    defer module.deinit();

    const vertex = module.glsl.vertex;
    try expectContains(vertex, "#version 330 core");
    try expectContains(vertex, "layout(location = 0) in vec2 corner;");
    try expectContains(vertex, "layout(location = 2) in vec4 tint;");
    try expectContains(vertex, "out vec2 uv;");
    try expectContains(vertex, "layout(std140) uniform Frame {");
    try expectContains(vertex, "    mat4 projection;");
    try expectContains(vertex, "uniform sampler2D atlas;");
    try expectContains(vertex, "void main() {");
    try expectContains(vertex, "vec2 world = (placement.xy + (corner * placement.zw));");
    try expectContains(vertex, "gl_Position = (projection * vec4(world, 0.0, 1.0));");

    const fragment = module.glsl.fragment;
    try expectContains(fragment, "in vec2 uv;");
    try expectContains(fragment, "out vec4 fluxion_target;");
    try expectContains(fragment, "fluxion_target = (texture(atlas, uv) * colour);");
    // The vertex stage's inputs are not the fragment stage's.
    try expectMissing(fragment, "in vec2 corner;");
}

test "the sprite shader, as HLSL" {
    var module = try build(sprites);
    defer module.deinit();

    const vertex = module.hlsl.vertex;
    try expectContains(vertex, "cbuffer Frame : register(b0) {");
    try expectContains(vertex, "    float4x4 projection : packoffset(c0.x);");
    try expectContains(vertex, "Texture2D atlas : register(t0);");
    try expectContains(vertex, "SamplerState atlas_sampler : register(s0);");
    try expectContains(vertex, "struct FluxionInput {");
    try expectContains(vertex, "    float2 corner : ATTR0;");
    try expectContains(vertex, "    float4 tint : ATTR2;");
    try expectContains(vertex, "struct FluxionVaryings {");
    try expectContains(vertex, "    float4 fluxion_position : SV_POSITION;");
    try expectContains(vertex, "    float2 uv : TEXCOORD0;");
    try expectContains(vertex, "    float4 colour : TEXCOORD1;");
    try expectContains(vertex, "FluxionVaryings main(FluxionInput fluxion_in) {");
    try expectContains(vertex, "float2 world = (fluxion_in.placement.xy + (fluxion_in.corner * fluxion_in.placement.zw));");
    // The one that matters: a matrix times a vector is a call, not a `*`.
    try expectContains(vertex, "fluxion_out.fluxion_position = mul(projection, float4(world, 0.0, 1.0));");
    try expectContains(vertex, "return fluxion_out;");

    const fragment = module.hlsl.fragment;
    try expectContains(fragment, "float4 main(FluxionVaryings fluxion_in) : SV_TARGET {");
    try expectContains(fragment, "fluxion_target = (atlas.Sample(atlas_sampler, fluxion_in.uv) * fluxion_in.colour);");
    try expectContains(fragment, "return fluxion_target;");
    // A fragment shader takes the varyings; it has no input struct of its own.
    try expectMissing(fragment, "struct FluxionInput");
}

test "the sprite shader, as GLSL ES" {
    var module = try build(sprites);
    defer module.deinit();

    for ([_][:0]const u8{ module.glsl_es.vertex, module.glsl_es.fragment }) |stage| {
        // On the very first line. A WebGL 2 context compiles a shader
        // without it as GLSL ES 1.00, and says `in` is not a word rather than
        // that the version is missing.
        try testing.expect(std.mem.startsWith(u8, stage, "#version 300 es\n"));
        // One precision, in both stages: the block they both see has to be
        // seen at one precision, or the program does not link.
        try expectContains(stage, "precision highp float;");
        try expectContains(stage, "precision highp int;");
        try expectContains(stage, "precision highp sampler2D;");
        try expectMissing(stage, "core");
    }

    // And from there on, the GLSL it always was.
    try expectContains(module.glsl_es.vertex, "layout(location = 0) in vec2 corner;");
    try expectContains(module.glsl_es.vertex, "layout(std140) uniform Frame {");
    try expectContains(module.glsl_es.fragment, "out vec4 fluxion_target;");
    try expectContains(module.glsl_es.fragment, "fluxion_target = (texture(atlas, uv) * colour);");
}

/// Everything the GLSL emitter writes, in one shader: a block, a texture, a
/// constant, a function, both index builtins, a loop with a whole-number
/// counter, both branches of an `if`, a ternary, a `discard`, and every
/// function one of the languages spells its own way.
const everything =
    \\attribute vec2 corner : 0;
    \\varying vec2 uv;
    \\uniform Frame : 0 { mat4 projection; float time; }
    \\texture2d atlas : 0;
    \\const float wobble = 0.02;
    \\
    \\vec2 sway(vec2 at, float seconds) {
    \\    return at + vec2(sin(seconds) * wobble, 0.0);
    \\}
    \\
    \\vertex {
    \\    float lane = float(vertex_index) + float(instance_index);
    \\    uv = corner;
    \\    position = projection * vec4(sway(corner, time + lane), 0.0, 1.0);
    \\}
    \\
    \\fragment {
    \\    float total = 0.0;
    \\    for (int i = 0; i < 4; i += 1) { total += 0.25; }
    \\    if (total > 0.9) { total = 1.0; } else { discard; }
    \\    while (total < 0.0) { total += 1.0; }
    \\    float edge = saturate(mod(time, 1.0)) + atan2(uv.y, uv.x) + inversesqrt(2.0);
    \\    edge = edge + ddx(uv.x) + ddy(uv.y) + fract(total);
    \\    vec4 texel = sample(atlas, uv);
    \\    target = mix(texel, texel * vec4(edge), total > 0.5 ? 1.0 : 0.0);
    \\}
;

/// Cut each header off and compare what is left, byte for byte.
fn expectSameBody(core: []const u8, es: []const u8) !void {
    const core_header = glsl.Dialect.core.header();
    const es_header = glsl.Dialect.es.header();
    try testing.expect(std.mem.startsWith(u8, core, core_header));
    try testing.expect(std.mem.startsWith(u8, es, es_header));
    try testing.expectEqualStrings(core[core_header.len..], es[es_header.len..]);
}

test "GLSL ES is GLSL 3.30 core under a different head" {
    // The promise `glsl.Dialect` makes, held to: a change that made the two
    // differ anywhere below the header - an implicit conversion, a feature
    // one of them has not got - fails here rather than in somebody's
    // browser.
    for ([_][]const u8{ sprites, everything }) |source| {
        var module = try build(source);
        defer module.deinit();
        try expectSameBody(module.glsl.vertex, module.glsl_es.vertex);
        try expectSameBody(module.glsl.fragment, module.glsl_es.fragment);
    }
}

test "what the shader said about itself" {
    var module = try build(sprites);
    defer module.deinit();

    try testing.expectEqual(@as(usize, 3), module.attributes.len);
    try testing.expectEqualStrings("placement", module.attributes[1].name);
    try testing.expectEqual(@as(u32, 1), module.attributes[1].location);
    try testing.expectEqual(shader.Type.vec4, module.attributes[1].ty);

    try testing.expectEqual(@as(usize, 1), module.blocks.len);
    const frame = module.block("Frame").?;
    try testing.expectEqual(@as(u32, 0), frame.slot);
    try testing.expectEqual(@as(u32, 64), frame.size);
    try testing.expectEqual(@as(?u32, 0), frame.offsetOf("projection"));

    try testing.expectEqual(@as(usize, 1), module.textures.len);
    try testing.expectEqualStrings("atlas", module.textures[0].name);

    // The two lists a pipeline is described with, in slot order.
    const blocks = (try module.uniformBlockNames()).?;
    try testing.expectEqual(@as(usize, 1), blocks.len);
    try testing.expectEqualStrings("Frame", blocks[0]);
    const textures = (try module.textureNames()).?;
    try testing.expectEqualStrings("atlas", textures[0]);
    // Asked twice, worked out once.
    try testing.expectEqual(blocks.ptr, (try module.uniformBlockNames()).?.ptr);
}

test "a block's fields are laid out where both APIs put them" {
    var module = try build(
        \\uniform Frame : 0 {
        \\    vec3 direction;
        \\    float strength;
        \\    mat4 projection;
        \\    vec2 offset;
        \\}
        \\vertex { position = vec4(direction * strength, offset.x); position = position * projection; }
        \\fragment { target = vec4(1.0); }
    );
    defer module.deinit();

    const frame = module.blocks[0];
    // A vec3 is twelve bytes; a float packs into the four after it rather
    // than starting a register of its own.
    try testing.expectEqual(@as(?u32, 0), frame.offsetOf("direction"));
    try testing.expectEqual(@as(?u32, 12), frame.offsetOf("strength"));
    // A matrix starts a register.
    try testing.expectEqual(@as(?u32, 16), frame.offsetOf("projection"));
    try testing.expectEqual(@as(?u32, 80), frame.offsetOf("offset"));
    // And the whole block is a multiple of sixteen.
    try testing.expectEqual(@as(u32, 96), frame.size);

    // The HLSL target pins the same offsets instead of letting Direct3D pack
    // a vec3 or a matrix gap differently from std140.
    try expectContains(module.hlsl.vertex, "float3 direction : packoffset(c0.x);");
    try expectContains(module.hlsl.vertex, "float strength : packoffset(c0.w);");
    try expectContains(module.hlsl.vertex, "float4x4 projection : packoffset(c1.x);");
    try expectContains(module.hlsl.vertex, "float2 offset : packoffset(c5.x);");
}

test "an array in a block is an element a register, read an element at a time by an int" {
    var module = try build(
        \\uniform Lights : 0 {
        \\    vec4 colours[4];
        \\    float count;
        \\    mat4 bones[2];
        \\    float weights[3];
        \\    vec2 after;
        \\}
        \\vertex {
        \\    vec4 sum = vec4(0.0);
        \\    for (int i = 0; i < 4; i += 1) {
        \\        sum += colours[i] * weights[i % 3];
        \\    }
        \\    position = bones[1] * sum + vec4(count, after.x, after.y, 1.0);
        \\}
        \\fragment { target = colours[2].xyzw; }
    );
    defer module.deinit();

    const lights = module.blocks[0];
    try testing.expectEqual(@as(u32, 4), lights.fields[0].count);
    try testing.expectEqual(@as(u32, 0), lights.fields[1].count);
    // Four registers of colours; a float after them starts the next one;
    // the matrices start on a register too, and the floats each take one.
    try testing.expectEqual(@as(?u32, 0), lights.offsetOf("colours"));
    try testing.expectEqual(@as(?u32, 64), lights.offsetOf("count"));
    try testing.expectEqual(@as(?u32, 80), lights.offsetOf("bones"));
    try testing.expectEqual(@as(?u32, 208), lights.offsetOf("weights"));
    // What comes after an array starts a register, as std140 says.
    try testing.expectEqual(@as(?u32, 256), lights.offsetOf("after"));
    try testing.expectEqual(@as(u32, 272), lights.size);

    try expectContains(module.glsl.vertex, "vec4 colours[4];");
    try expectContains(module.glsl.vertex, "colours[i]");
    try expectContains(module.glsl_es.fragment, "colours[2]");
    try expectContains(module.hlsl.vertex, "float4 colours[4] : packoffset(c0.x);");
    try expectContains(module.hlsl.vertex, "float count : packoffset(c4.x);");
    try expectContains(module.hlsl.vertex, "float4x4 bones[2] : packoffset(c5.x);");
    try expectContains(module.hlsl.vertex, "float weights[3] : packoffset(c13.x);");
    try expectContains(module.hlsl.vertex, "float2 after : packoffset(c16.x);");
}

test "an array is read an element at a time, by an int within it, and holds no first value" {
    const head =
        \\uniform Lights : 0 { vec4 colours[4]; }
        \\vertex { position = vec4(0.0); }
        \\
    ;
    try expectRefused(head ++ "fragment { target = colours; }", "an array of 4");
    try expectRefused(head ++ "fragment { target = colours[1.5]; }", "chosen by an int");
    try expectRefused(head ++ "fragment { target = colours[4]; }", "from nought to 3");
    try expectRefused(
        \\uniform Lights : 0 { vec4 colours[4] = vec4(1.0); }
        \\vertex { position = colours[0]; }
        \\fragment { target = vec4(1.0); }
    , "no first value");
    try expectRefused(
        \\uniform Lights : 0 { vec4 colours[0]; }
        \\vertex { position = colours[0]; }
        \\fragment { target = vec4(1.0); }
    , "one element or more");
    try expectRefused(
        \\uniform Lights : 0 { vec4 colour; }
        \\vertex { position = colour[0]; }
        \\fragment { target = vec4(1.0); }
    , "only an array has elements");
    try expectRefused(
        \\uniform Lights : 0 { vec4 colours[2]; }
        \\vertex { colours[0] = vec4(1.0); position = colours[1]; }
        \\fragment { target = vec4(1.0); }
    , "cannot be written");
}

test "a vector filled from one scalar is a cast in HLSL" {
    var module = try build(
        \\vertex { position = vec4(0.5); }
        \\fragment { float grey = float(2) * 0.5; target = vec4(grey); }
    );
    defer module.deinit();

    // GLSL fills a vector from one scalar and HLSL does not, so what comes
    // out there is the cast that broadcasts.
    try expectContains(module.glsl.vertex, "gl_Position = vec4(0.5);");
    try expectContains(module.hlsl.vertex, "fluxion_out.fluxion_position = ((float4)(0.5));");
    try expectContains(module.glsl.fragment, "float grey = (float(2) * 0.5);");
    try expectContains(module.hlsl.fragment, "float grey = (((float)(2)) * 0.5);");
    // And a vector built from parts is still a constructor on both.
    try expectContains(module.hlsl.fragment, "((float4)(grey))");
}

test "an integer where a float belongs comes out as a float" {
    var module = try build(
        \\vertex { position = vec4(1, 2, 3, 1); }
        \\fragment { float half_way = 1; target = vec4(half_way); }
    );
    defer module.deinit();

    try expectContains(module.glsl.vertex, "gl_Position = vec4(1.0, 2.0, 3.0, 1.0);");
    try expectContains(module.hlsl.vertex, "fluxion_out.fluxion_position = float4(1.0, 2.0, 3.0, 1.0);");
    try expectContains(module.glsl.fragment, "float half_way = 1.0;");
    // A whole number used as one stays whole.
    var counter = try build(
        \\vertex { position = vec4(0.0); for (int i = 0; i < 4; i += 1) { position.x += 1.0; } }
        \\fragment { target = vec4(1.0); }
    );
    defer counter.deinit();
    try expectContains(counter.glsl.vertex, "for (int i = 0; (i < 4); i += 1) {");
}

test "the functions that are spelled differently are spelled differently" {
    var module = try build(
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(0.0); }
        \\fragment {
        \\    float a = fract(uv.x);
        \\    float b = mix(a, 1.0, 0.5);
        \\    float c = inversesqrt(b);
        \\    float d = saturate(c);
        \\    float e = atan2(uv.y, uv.x);
        \\    float f = atan(uv.x);
        \\    float g = ddx(f) + ddy(f);
        \\    target = vec4(d, e, g, 1.0);
        \\}
    );
    defer module.deinit();

    const gl = module.glsl.fragment;
    try expectContains(gl, "float a = fract(uv.x);");
    try expectContains(gl, "float b = mix(a, 1.0, 0.5);");
    try expectContains(gl, "float c = inversesqrt(b);");
    try expectContains(gl, "float d = clamp(c, 0.0, 1.0);");
    try expectContains(gl, "float e = atan(uv.y, uv.x);");
    try expectContains(gl, "float f = atan(uv.x);");
    try expectContains(gl, "float g = (dFdx(f) + dFdy(f));");

    const hl = module.hlsl.fragment;
    try expectContains(hl, "float a = frac(fluxion_in.uv.x);");
    try expectContains(hl, "float b = lerp(a, 1.0, 0.5);");
    try expectContains(hl, "float c = rsqrt(b);");
    try expectContains(hl, "float d = saturate(c);");
    try expectContains(hl, "float e = atan2(fluxion_in.uv.y, fluxion_in.uv.x);");
    try expectContains(hl, "float f = atan(fluxion_in.uv.x);");
    try expectContains(hl, "float g = (ddx(f) + ddy(f));");
}

test "a picture is read with the level the derivatives choose moved by a bias, in the fragment stage alone" {
    var module = try build(
        \\attribute vec2 corner : 0;
        \\varying vec2 uv;
        \\uniform Frame : 0 { vec4 knobs; }
        \\texture2d picture : 0;
        \\vertex {
        \\    uv = corner;
        \\    position = vec4(corner, 0.0, 1.0);
        \\}
        \\fragment { target = sample_bias(picture, uv, knobs.x); }
    );
    defer module.deinit();
    try expectContains(module.glsl.fragment, "texture(picture, uv, knobs.x)");
    try expectContains(module.glsl_es.fragment, "texture(picture, uv, knobs.x)");
    try expectContains(module.hlsl.fragment, "picture.SampleBias(picture_sampler, fluxion_in.uv, knobs.x)");
}

test "a shadow map is compared with, at level zero, in a loop; a picture is read at a level" {
    var module = try build(
        \\attribute vec3 spot : 0;
        \\varying vec3 seen;
        \\varying float lift;
        \\uniform Light : 0 { mat4 to_light; vec4 texel; }
        \\texture2d heights : 0;
        \\texture2d_shadow shadows : 1;
        \\vertex {
        \\    lift = sample_level(heights, spot.xy, 0.0).x;
        \\    seen = (to_light * vec4(spot, 1.0)).xyz;
        \\    position = vec4(spot, 1.0);
        \\}
        \\fragment {
        \\    float lit = 0.0;
        \\    for (int i = 0; i < 4; i = i + 1) {
        \\        lit = lit + sample_compare(shadows, seen.xy + vec2(float(i), 0.0) * texel.xy, seen.z);
        \\    }
        \\    target = vec4(vec3(lit * 0.25 + lift), 1.0);
        \\}
    );
    defer module.deinit();

    try expectContains(module.glsl.vertex, "textureLod(heights, spot.xy, 0.0)");
    try expectContains(module.glsl.fragment, "uniform highp sampler2DShadow shadows;");
    try expectContains(module.glsl.fragment, "uniform sampler2D heights;");
    try expectContains(module.glsl.fragment, "textureLod(shadows, vec3((seen.xy + (vec2(float(i), 0.0) * texel.xy)), seen.z), 0.0)");
    try expectContains(module.hlsl.vertex, "heights.SampleLevel(heights_sampler, fluxion_in.spot.xy, 0.0)");
    try expectContains(module.hlsl.fragment, "SamplerComparisonState shadows_sampler : register(s1);");
    try expectContains(module.hlsl.fragment, "SamplerState heights_sampler : register(s0);");
    try expectContains(module.hlsl.fragment, "shadows.SampleCmpLevelZero(shadows_sampler, ");

    // What is bound there is said, so a program can bind a depth texture
    // and a sampler that compares.
    try testing.expectEqual(@as(usize, 2), module.textures.len);
    try testing.expect(!module.textures[0].shadow);
    try testing.expect(module.textures[1].shadow);
}

test "a volume is read at a place inside it, filtered or at a level, and is said to be one" {
    var module = try build(@import("corpus.zig").volume);
    defer module.deinit();

    try expectContains(module.glsl.fragment, "uniform highp sampler3D fog;");
    try expectContains(module.glsl_es.fragment, "uniform highp sampler3D fog;");
    try expectContains(module.glsl.fragment, "texture(fog, inside)");
    try expectContains(module.glsl.vertex, "textureLod(fog, spot, 0.0)");
    try expectContains(module.hlsl.fragment, "Texture3D fog : register(t0);");
    try expectContains(module.hlsl.fragment, "SamplerState fog_sampler : register(s0);");
    try expectContains(module.hlsl.fragment, "Texture2D picture : register(t1);");
    try expectContains(module.hlsl.fragment, "fog.Sample(fog_sampler, fluxion_in.inside)");
    try testing.expect(module.spirv.fragment.len > 0 and module.spirv.vertex.len > 0);

    try testing.expectEqual(@as(usize, 2), module.textures.len);
    try testing.expect(module.textures[0].volume and !module.textures[0].shadow);
    try testing.expect(!module.textures[1].volume);
}

test "layers of a picture are read at a place and a layer, filtered, at a level or by a bias, and are said to be layers" {
    var module = try build(@import("corpus.zig").layered);
    defer module.deinit();

    try expectContains(module.glsl.fragment, "uniform highp sampler2DArray maps;");
    try expectContains(module.glsl_es.fragment, "uniform highp sampler2DArray maps;");
    try expectContains(module.glsl.fragment, "texture(maps, vec3(at, 2.0))");
    try expectContains(module.glsl.fragment, "textureLod(maps, vec3(at, 3.0), 2.0)");
    try expectContains(module.glsl.fragment, "texture(maps, vec3(at, 4.0), (-0.5))");
    try expectContains(module.glsl.vertex, "textureLod(maps, vec3(spot.xy, 1.0), 0.0)");
    try expectContains(module.hlsl.fragment, "Texture2DArray maps : register(t0);");
    try expectContains(module.hlsl.fragment, "SamplerState maps_sampler : register(s0);");
    try expectContains(module.hlsl.fragment, "maps.SampleBias(maps_sampler, float3(fluxion_in.at, 4.0), (-0.5))");
    try testing.expect(module.spirv.fragment.len > 0 and module.spirv.vertex.len > 0);

    try testing.expectEqual(@as(usize, 2), module.textures.len);
    try testing.expect(module.textures[0].layered and !module.textures[0].volume and !module.textures[0].shadow);
    try testing.expect(!module.textures[1].layered);
}

test "a private value is what a stage's functions share, a stage of its own each" {
    var module = try build(
        \\attribute vec2 corner : 0;
        \\private vec4 coat;
        \\private float weight;
        \\void setCoat(float w) {
        \\    coat = vec4(w);
        \\    coat.xy = vec2(w * 2.0);
        \\    weight = w;
        \\}
        \\vec4 coated() {
        \\    return coat * weight;
        \\}
        \\vertex {
        \\    setCoat(0.5);
        \\    position = coated();
        \\}
        \\fragment {
        \\    setCoat(1.0);
        \\    target = coated();
        \\}
    );
    defer module.deinit();
    try expectContains(module.glsl.fragment, "vec4 coat;\nfloat weight;\n");
    try expectContains(module.glsl_es.vertex, "vec4 coat;\nfloat weight;\n");
    try expectContains(module.hlsl.fragment, "static float4 coat;\nstatic float weight;\n");
    try testing.expect(module.spirv.fragment.len > 0 and module.spirv.vertex.len > 0);
}

test "a private value is a number, and its name is its own" {
    try expectRefused(
        \\private texture2d picture;
        \\vertex { position = vec4(0.0); }
        \\fragment { target = vec4(0.0); }
    , "private value");
    try expectRefused(
        \\private vec4 coat;
        \\const float coat = 1.0;
        \\vertex { position = vec4(0.0); }
        \\fragment { target = vec4(0.0); }
    , "coat");
}

test "layers are read at three numbers, and are not compared with" {
    try expectRefused(
        \\texture2d_array maps : 0;
        \\vertex { position = vec4(0.0); }
        \\fragment { target = sample(maps, vec2(0.5)); }
    , "the coordinate");
    try expectRefused(
        \\texture2d_array maps : 0;
        \\vertex { position = vec4(0.0); }
        \\fragment { target = vec4(sample_compare(maps, vec2(0.5), 0.5)); }
    , "sample_compare");
}

test "a volume is read at three numbers, and a picture at two" {
    try expectRefused(
        \\texture3d fog : 0;
        \\vertex { position = vec4(0.0); }
        \\fragment { target = sample(fog, vec2(0.5)); }
    , "the coordinate");
    try expectRefused(
        \\texture2d picture : 0;
        \\vertex { position = vec4(0.0); }
        \\fragment { target = sample(picture, vec3(0.5)); }
    , "the coordinate");
}

test "a loop that is to stay a loop is [loop] in HLSL, one to be unrolled [unroll], and GLSL has neither" {
    var module = try build(
        \\varying vec2 uv;
        \\vertex {
        \\    uv = vec2(0.0);
        \\    position = vec4(0.0, 0.0, 0.0, 1.0);
        \\}
        \\fragment {
        \\    float total = 0.0;
        \\    [[dont_unroll]] for (int i = 0; i < 8; i += 1) {
        \\        total = total + uv.x * float(i);
        \\    }
        \\    [[unroll]] for (int j = 0; j < 2; j += 1) {
        \\        total = total + uv.y;
        \\    }
        \\    [[dont_unroll]] while (total > 1.0) {
        \\        total = total * 0.5;
        \\    }
        \\    for (int k = 0; k < 2; k += 1) {
        \\        total = total + 1.0;
        \\    }
        \\    target = vec4(total);
        \\}
    );
    defer module.deinit();

    try expectContains(module.hlsl.fragment, "[loop] for (int i = 0; ");
    try expectContains(module.hlsl.fragment, "[unroll] for (int j = 0; ");
    try expectContains(module.hlsl.fragment, "[loop] while (");
    // A loop that says nothing is left to the compiler, as before.
    try expectContains(module.hlsl.fragment, "    for (int k = 0; ");
    try expectMissing(module.hlsl.fragment, "] for (int k");
    // GLSL 3.30 and GLSL ES 3.00 have no attribute for it: the loops are as
    // they were.
    try expectMissing(module.glsl.fragment, "[");
    try expectMissing(module.glsl_es.fragment, "unroll");
    try expectContains(module.glsl.fragment, "for (int i = 0; ");
}

test "a shadow map and a picture are read each its own way" {
    try expectRefused(
        \\texture2d_shadow shadows : 0;
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(0.0); }
        \\fragment { target = sample(shadows, uv); }
    , "a texture2d_shadow is read with `sample_compare`");
    try expectRefused(
        \\texture2d picture : 0;
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(0.0); }
        \\fragment { target = vec4(sample_compare(picture, uv, 0.5)); }
    , "compares with a texture2d_shadow, and this is a texture2d");
    try expectRefused(
        \\texture2d picture : 0;
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(0.0); }
        \\fragment { target = sample_level(picture, uv); }
    , "`sample_level` takes 3 arguments, and this passes 2");
    try expectRefused(
        \\texture2d_shadow shadows : 0;
        \\vertex { position = vec4(0.0); }
        \\fragment { texture2d_shadow other = shadows; target = vec4(1.0); }
    , "a local cannot be sampler2DShadow");
}

test "mod is GLSL's mod on both sides" {
    var module = try build(
        \\vertex { position = vec4(0.0); }
        \\fragment { float t = mod(0.5, 2.0); target = vec4(t); }
    );
    defer module.deinit();

    try expectContains(module.glsl.fragment, "float t = mod(0.5, 2.0);");
    // HLSL's `fmod` takes the sign of the numerator and GLSL's does not, so
    // what comes out is the definition rather than the name.
    try expectContains(module.hlsl.fragment, "float t = ((0.5) - (2.0) * floor((0.5) / (2.0)));");
    try expectMissing(module.hlsl.fragment, "fmod");
}

test "a matrix product is a call and a componentwise one is not" {
    var module = try build(
        \\uniform Frame : 0 { mat4 a; mat4 b; float s; }
        \\vertex {
        \\    mat4 product = a * b;
        \\    mat4 scaled = a * s;
        \\    position = product * vec4(1.0);
        \\    position = scaled * position;
        \\}
        \\fragment { target = vec4(1.0); }
    );
    defer module.deinit();

    const gl = module.glsl.vertex;
    try expectContains(gl, "mat4 product = (a * b);");
    try expectContains(gl, "mat4 scaled = (a * s);");

    const hl = module.hlsl.vertex;
    try expectContains(hl, "float4x4 product = mul(a, b);");
    // A matrix and a lone float is componentwise in both, so it stays a `*`.
    try expectContains(hl, "float4x4 scaled = (a * s);");
    try expectContains(hl, "fluxion_out.fluxion_position = mul(product, ((float4)(1.0)));");
}

test "a user function is emitted into both stages, once each" {
    var module = try build(
        \\uniform Frame : 0 { float gamma; }
        \\vec3 encode(vec3 raw) {
        \\    return pow(raw, vec3(gamma));
        \\}
        \\vertex { position = vec4(encode(vec3(1.0)), 1.0); }
        \\fragment { target = vec4(encode(vec3(0.5)), 1.0); }
    );
    defer module.deinit();

    try expectContains(module.glsl.vertex, "vec3 encode(vec3 raw);");
    try expectContains(module.glsl.vertex, "vec3 encode(vec3 raw) {");
    try expectContains(module.glsl.fragment, "vec3 encode(vec3 raw) {");
    try expectContains(module.hlsl.vertex, "float3 encode(float3 raw) {");
    try expectContains(module.hlsl.fragment, "float3 encode(float3 raw) {");
    try expectContains(module.hlsl.fragment, "return pow(raw, ((float3)(gamma)));");
}

test "the index builtins cost a struct member only where they are used" {
    var module = try build(
        \\vertex {
        \\    float x = float(vertex_index) + float(instance_index);
        \\    position = vec4(x, 0.0, 0.0, 1.0);
        \\}
        \\fragment { target = vec4(1.0); }
    );
    defer module.deinit();

    try expectContains(module.glsl.vertex, "float(gl_VertexID)");
    try expectContains(module.glsl.vertex, "float(gl_InstanceID)");
    try expectContains(module.hlsl.vertex, "uint fluxion_vertex_index : SV_VertexID;");
    try expectContains(module.hlsl.vertex, "uint fluxion_instance_index : SV_InstanceID;");
    try expectContains(module.hlsl.vertex, "((float)(((int)fluxion_in.fluxion_vertex_index)))");

    var without = try build(
        \\vertex { position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    );
    defer without.deinit();
    try expectMissing(without.hlsl.vertex, "SV_VertexID");
}

test "control flow comes out as control flow" {
    var module = try build(
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(0.0); }
        \\fragment {
        \\    float total = 0.0;
        \\    for (int i = 0; i < 4; i += 1) {
        \\        total += 0.25;
        \\    }
        \\    if (total > 0.9) {
        \\        total = 1.0;
        \\    } else if (total > 0.5) {
        \\        total = 0.5;
        \\    } else {
        \\        discard;
        \\    }
        \\    while (total < 0.0) { total += 1.0; }
        \\    target = vec4(total > 0.5 ? 1.0 : 0.0);
        \\}
    );
    defer module.deinit();

    for ([_][:0]const u8{ module.glsl.fragment, module.hlsl.fragment }) |source| {
        try expectContains(source, "for (int i = 0; (i < 4); i += 1) {");
        try expectContains(source, "if ((total > 0.9)) {");
        try expectContains(source, "} else {");
        try expectContains(source, "discard;");
        try expectContains(source, "while ((total < 0.0)) {");
        try expectContains(source, "((total > 0.5) ? 1.0 : 0.0)");
    }
}

// -------------------------------------------------------------------------
// What it refuses
// -------------------------------------------------------------------------

test "a name that is nothing is named" {
    try expectRefused(
        \\vertex { position = vec4(nonsense, 0.0, 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "`nonsense` is not anything this shader declared");
}

test "every builtin's name is the builtin's, and nothing else may be called it" {
    inline for (comptime std.enums.values(shader.Builtin)) |builtin| {
        // The words of rays are names like any other without a raytree.
        const name = @tagName(builtin);
        const rays = comptime std.mem.startsWith(u8, name, "ray_") or std.mem.startsWith(u8, name, "candidate_");
        try expectRefused((if (rays) "raytree world : 0;\n" else "") ++ "vertex { float " ++ @tagName(builtin) ++ " = 1.0; position = vec4(" ++ @tagName(builtin) ++
            ", 0.0, 0.0, 1.0); }\nfragment { target = vec4(1.0); }", "`" ++ @tagName(builtin) ++ "` is a function this language brings with it");
    }
}

test "the stages cannot reach into each other" {
    try expectRefused(
        \\attribute vec2 corner : 0;
        \\vertex { position = vec4(corner, 0.0, 1.0); }
        \\fragment { target = vec4(corner, 0.0, 1.0); }
    , "only the vertex stage has");
    try expectRefused(
        \\vertex { position = vec4(1.0); target = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "`target` belongs to the fragment stage");
    try expectRefused(
        \\vertex { position = vec4(1.0); }
        \\fragment { target = vec4(1.0); discard; position = vec4(1.0); }
    , "`position` belongs to the vertex stage");
}

test "a stage that draws nothing says so" {
    try expectRefused(
        \\vertex { float x = 1.0; }
        \\fragment { target = vec4(1.0); }
    , "never writes `position`");
    try expectRefused(
        \\vertex { position = vec4(1.0); }
        \\fragment { float x = 1.0; }
    , "never writes `target`");
    try expectRefused("fragment { target = vec4(1.0); }", "no vertex stage");
    try expectRefused("vertex { position = vec4(1.0); }", "no fragment stage");
}

test "a cube is read by a direction, at a level or moved by a bias, and its face's size is known" {
    const source =
        \\attribute vec3 spot : 0;
        \\varying vec3 normal;
        \\texture_cube sky : 0;
        \\vertex {
        \\    normal = spot;
        \\    position = vec4(spot, 1.0) + sample_level(sky, spot, 0.0) * 0.0;
        \\}
        \\fragment {
        \\    ivec2 face = texture_size(sky, 0);
        \\    vec4 near = sample(sky, normal);
        \\    vec4 blurred = sample_level(sky, normal, 4.0);
        \\    vec4 sharp = sample_bias(sky, normal, -1.0);
        \\    target = near + blurred + sharp + vec4(float(face.x));
        \\}
    ;
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = shader.compile(testing.allocator, source, &log.writer) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
    defer module.deinit();
    try expectContains(module.glsl.fragment, "uniform highp samplerCube sky;");
    try expectContains(module.glsl_es.fragment, "uniform highp samplerCube sky;");
    try expectContains(module.hlsl.fragment, "TextureCube sky : register(t0);");
    try expectContains(module.hlsl.fragment, "sky.Sample(sky_sampler, ");
    try toolchain.checkShader(testing.allocator, "a cube read by a direction", source, true, .{});

    // A cube has no texel at a place, and is read by three numbers.
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\texture_cube sky : 0;
        \\vertex { position = vec4(1.0); }
        \\fragment { target = texel_fetch(sky, ivec2(0), 0); }
    , &log.writer));
    try expectContains(log.written(), "read by a direction");
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\texture_cube sky : 0;
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(1.0); }
        \\fragment { target = sample(sky, uv); }
    , &log.writer));
    try expectContains(log.written(), "a vec3 was wanted");
}

test "a texel is read where it is and a level's size is known, on every kind of texture" {
    const source =
        \\attribute vec2 corner : 0;
        \\varying vec2 uv;
        \\texture2d picture : 0;
        \\texture3d volume : 1;
        \\texture2d_array layers : 2;
        \\vertex {
        \\    ivec2 across = texture_size(picture, 0);
        \\    uv = corner * vec2(across);
        \\    position = vec4(corner, 0.0, 1.0) + texel_fetch(picture, ivec2(0), 0) * 0.0;
        \\}
        \\fragment {
        \\    ivec2 at = ivec2(frag_coord);
        \\    ivec3 deep = texture_size(volume, 1);
        \\    ivec3 stack = texture_size(layers, 0);
        \\    vec4 a = texel_fetch(picture, at, 0);
        \\    vec4 b = texel_fetch(volume, ivec3(at, deep.z - 1), 1);
        \\    vec4 c = texel_fetch(layers, ivec3(at, stack.z - 1), 0);
        \\    target = a + b + c + vec4(uv, 0.0, 0.0);
        \\}
    ;
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = shader.compile(testing.allocator, source, &log.writer) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
    defer module.deinit();
    try expectContains(module.glsl.fragment, "texelFetch(picture, at, 0)");
    try expectContains(module.glsl.fragment, "textureSize(volume, 1)");
    try expectContains(module.hlsl.fragment, "picture.Load(fluxion_texel(at, 0))");
    try expectContains(module.hlsl.fragment, "fluxion_size_layers(0)");
    try expectContains(module.hlsl.fragment, "layers.GetDimensions((uint)level, w, h, d, levels)");
    try toolchain.checkShader(testing.allocator, "texels fetched and sizes read", source, true, .{});

    // A shadow map is compared with, not read.
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\texture2d_shadow shade : 0;
        \\vertex { position = vec4(1.0); }
        \\fragment { target = texel_fetch(shade, ivec2(0), 0); }
    , &log.writer));
    try expectContains(log.written(), "read with `sample_compare`");
    // Its place is in whole numbers.
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\texture2d picture : 0;
        \\vertex { position = vec4(1.0); }
        \\fragment { target = texel_fetch(picture, vec2(0.5), 0); }
    , &log.writer));
    try expectContains(log.written(), "the texel's place is vec2, and a ivec2 was wanted");
}

test "whole numbers count, shift and mask, and are converted only when asked" {
    const source =
        \\attribute vec3 spot : 0;
        \\attribute uvec4 bones : 1;
        \\varying vec4 shade;
        \\uint mixed(uint seed, uint salt) {
        \\    uint h = seed ^ (salt << 5u);
        \\    h = h * 0x9E3779B1u;
        \\    h ^= h >> 16;
        \\    h += 7;
        \\    return h & 0xFFFFu;
        \\}
        \\vertex {
        \\    uvec4 picked = bones & uvec4(255u);
        \\    ivec2 cell = ivec2(spot.xy * 8.0);
        \\    cell = (cell + 1) % 4;
        \\    cell.x = -cell.x << 2;
        \\    int sum = cell.x + cell.y;
        \\    uint hash = mixed(picked.x | (picked.y << 8u), uint(sum));
        \\    bool odd = (hash & 1u) == 1u;
        \\    vec2 back = vec2(cell) + vec2(picked.zw);
        \\    shade = vec4(float(hash) / 65535.0, back, odd ? 1.0 : 0.0);
        \\    position = vec4(spot, 1.0) + vec4(float(~picked.x & 0u));
        \\}
        \\fragment { target = shade; }
    ;
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = shader.compile(testing.allocator, source, &log.writer) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
    defer module.deinit();
    for ([_][]const u8{ module.glsl.vertex, module.glsl_es.vertex }) |text| {
        // A whole number beside a `uint` is written as one: GLSL turns no
        // `int` into a `uint` by itself.
        try expectContains(text, "(h >> 16u)");
        try expectContains(text, "h += 7u;");
        try expectContains(text, "in uvec4 bones;");
        try expectContains(text, "ivec2((spot.xy * 8.0))");
    }
    try expectContains(module.hlsl.vertex, "uint4 bones : ATTR1;");
    try expectContains(module.hlsl.vertex, "int2 cell");
    try toolchain.checkShader(testing.allocator, "whole numbers", source, true, .{});
}

test "whole numbers do not mix with each other or with floats unasked" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    const cases = [_]struct { []const u8, []const u8 }{
        .{ "int a = 1; uint b = 2u; int c = a + b;", "do not mix" },
        .{ "uint b = 2u; float c = b * 2.0;", "convert the whole numbers" },
        .{ "float f = 2.0; float g = ~f;", "`~`" },
        .{ "ivec2 v = ivec2(1); int s = 1 << v;", "not defined" },
        .{ "vec2 f = vec2(1.0); ivec2 v = ivec2(1) + f;", "convert" },
        .{ "float f = 1.5; int m = f & 1;", "bits of whole numbers" },
        .{ "uvec2 u = uvec2(ivec2(1, 2)); ivec2 v = ivec2(u.x, 1);", "convert it" },
    };
    for (cases) |case| {
        log.clearRetainingCapacity();
        const source = try std.fmt.allocPrint(testing.allocator, "vertex {{ {s} position = vec4(1.0); }}\nfragment {{ target = vec4(1.0); }}", .{case[0]});
        defer testing.allocator.free(source);
        try testing.expectError(error.CompileFailed, shader.compile(testing.allocator, source, &log.writer));
        expectContains(log.written(), case[1]) catch |err| {
            std.debug.print("\n`{s}` said:\n{s}\n", .{ case[0], log.written() });
            return err;
        };
    }
    // Nor do they cross between the stages but as an `int`.
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\varying uvec2 seeds;
        \\vertex { seeds = uvec2(1u); position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , &log.writer));
    try expectContains(log.written(), "a varying of whole numbers is an `int`");
}

test "the fragment stage gives its own depth, from where it is and which side it shows" {
    const source =
        \\attribute vec3 spot : 0;
        \\varying vec2 uv;
        \\vertex { uv = spot.xy; position = vec4(spot, 1.0); }
        \\fragment {
        \\    vec2 pixel = frag_coord / 64.0;
        \\    if (front_facing) {
        \\        frag_depth = 0.25 + pixel.x * 0.0;
        \\    }
        \\    target = vec4(uv, pixel);
        \\}
    ;
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = shader.compile(testing.allocator, source, &log.writer) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
    defer module.deinit();
    // The rasterizer's depth first, so a path that writes none keeps it.
    for ([_][]const u8{ module.glsl.fragment, module.glsl_es.fragment }) |text| {
        try expectContains(text, "gl_FragDepth = gl_FragCoord.z;");
        try expectContains(text, "gl_FragDepth = ");
        try expectContains(text, "gl_FragCoord.xy");
        try expectContains(text, "gl_FrontFacing");
    }
    try expectContains(module.hlsl.fragment, "SV_DEPTH");
    try expectContains(module.hlsl.fragment, "SV_TARGET");
    try expectContains(module.hlsl.fragment, "bool fluxion_front_facing : SV_IsFrontFace");
    try expectContains(module.hlsl.fragment, "float fluxion_depth = fluxion_in.fluxion_position.z;");
    try expectContains(module.hlsl.fragment, "fluxion_in.fluxion_position.xy");
    // A vertex stage has none of the three.
    try testing.expect(std.mem.find(u8, module.glsl.vertex, "gl_FragDepth") == null);
    try toolchain.checkShader(testing.allocator, "a depth of the fragment's own", source, true, .{});

    // Depth alone, as a picture of depths is copied: nothing but the depth.
    const copy =
        \\attribute vec2 corner : 0;
        \\varying vec2 uv;
        \\texture2d depths : 0;
        \\vertex { uv = corner; position = vec4(corner * 2.0 - 1.0, 0.0, 1.0); }
        \\fragment { frag_depth = sample_level(depths, uv, 0.0).r; }
    ;
    log.clearRetainingCapacity();
    var only = shader.compileWith(testing.allocator, copy, &log.writer, .{ .depth_only = true }) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
    defer only.deinit();
    try expectContains(only.hlsl.fragment, "float fluxion_depth : SV_DEPTH;");
    try testing.expect(std.mem.find(u8, only.hlsl.fragment, "SV_TARGET") == null);
    try testing.expect(std.mem.find(u8, only.glsl.fragment, "out vec4") == null);
    try toolchain.checkShaderWith(testing.allocator, "a depth copied from a picture", copy, true, .{}, .{ .depth_only = true });
}

test "the fragment stage's own are its alone, and only its depth is written" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\vertex { frag_depth = 0.5; position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , &log.writer));
    try expectContains(log.written(), "`frag_depth` belongs to the fragment stage");
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\vertex { position = vec4(1.0); }
        \\fragment { frag_coord = vec2(0.0); target = vec4(1.0); }
    , &log.writer));
    try expectContains(log.written(), "cannot be written");
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compile(testing.allocator,
        \\vertex { position = vec4(1.0); }
        \\fragment { if (front_facing == 1.0) { discard; } target = vec4(1.0); }
    , &log.writer));
    // A shader's own `frag_depth` is its own, and the stage's is untouched.
    log.clearRetainingCapacity();
    var own = try shader.compile(testing.allocator,
        \\vertex { position = vec4(1.0); }
        \\fragment { float frag_depth = 0.5; target = vec4(frag_depth); }
    , &log.writer);
    defer own.deinit();
    try testing.expect(std.mem.find(u8, own.glsl.fragment, "gl_FragDepth") == null);
    try testing.expect(std.mem.find(u8, own.hlsl.fragment, "SV_DEPTH") == null);
}

test "a depth-only shader gives no colour, in any language, and still discards" {
    const source =
        \\attribute vec3 spot : 0;
        \\varying vec2 uv;
        \\texture2d leaves : 0;
        \\vertex { uv = spot.xy; position = vec4(spot, 1.0); }
        \\fragment {
        \\    if (sample(leaves, uv).a < 0.5) {
        \\        discard;
        \\    }
        \\}
    ;
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = shader.compileWith(testing.allocator, source, &log.writer, .{ .depth_only = true }) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
    defer module.deinit();
    try testing.expect(module.depth_only);
    try testing.expect(std.mem.find(u8, module.glsl.fragment, "out vec4") == null);
    try testing.expect(std.mem.find(u8, module.glsl_es.fragment, "out vec4") == null);
    try expectContains(module.hlsl.fragment, "void main(");
    try testing.expect(std.mem.find(u8, module.hlsl.fragment, "SV_TARGET") == null);
    try expectContains(module.glsl.fragment, "discard;");
    try toolchain.checkShaderWith(testing.allocator, "a depth-only shader", source, true, .{}, .{ .depth_only = true });

    // Its colour is no one's to write.
    log.clearRetainingCapacity();
    try testing.expectError(error.CompileFailed, shader.compileWith(testing.allocator,
        \\vertex { position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , &log.writer, .{ .depth_only = true }));
    try expectContains(log.written(), "depth only");
}

test "the types have to add up" {
    try expectRefused(
        \\vertex { position = vec3(1.0, 1.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "is vec3, and a vec4 was wanted");
    try expectRefused(
        \\vertex { position = vec4(1.0, 2.0); }
        \\fragment { target = vec4(1.0); }
    , "wants 4 components, and this gives 2");
    try expectRefused(
        \\uniform Frame : 0 { mat4 m; }
        \\vertex { position = m * vec3(1.0, 1.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "multiplies a vec4, not a vec3");
    try expectRefused(
        \\vertex { position = vec4(1.0); }
        \\fragment { float x = 1.0 + true; target = vec4(x); }
    , "needs numbers");
}

test "a swizzle has to be one" {
    try expectRefused(
        \\attribute vec2 corner : 0;
        \\vertex { position = vec4(corner.xyz, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "a vec2 has no `z`");
    try expectRefused(
        \\attribute vec4 corner : 0;
        \\vertex { position = vec4(corner.xg, 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "mixes `xyzw` with `rgba`");
    try expectRefused(
        \\uniform Frame : 0 { float t; }
        \\vertex { position = vec4(t.x, 0.0, 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "only a vector has parts");
}

test "what cannot be written is not written" {
    try expectRefused(
        \\attribute vec2 corner : 0;
        \\vertex { corner = vec2(1.0); position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "it cannot be written");
    try expectRefused(
        \\uniform Frame : 0 { float t; }
        \\vertex { t = 1.0; position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "a uniform is what the program uploaded");
}

test "a function belongs to neither stage" {
    try expectRefused(
        \\attribute vec2 corner : 0;
        \\vec2 doubled() { return corner * 2.0; }
        \\vertex { position = vec4(doubled(), 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "only the vertex stage has");
    try expectRefused(
        \\varying vec2 uv;
        \\vec2 read() { return uv; }
        \\vertex { uv = vec2(0.0); position = vec4(read(), 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "shared by both stages; pass it in");
}

test "the comparisons that mean two things are refused" {
    try expectRefused(
        \\attribute vec2 corner : 0;
        \\vertex { position = vec4(1.0); if (corner == vec2(0.0)) { position = vec4(0.0); } }
        \\fragment { target = vec4(1.0); }
    , "compares two scalars");
}

test "there is no matrix literal, and the reason is given" {
    try expectRefused(
        \\vertex { mat4 m = mat4(1.0); position = m * vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "GLSL builds one from columns and HLSL from rows");
}

test "a name the emitter uses cannot be taken" {
    try expectRefused(
        \\attribute vec2 input : 0;
        \\vertex { position = vec4(input, 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "means something to GLSL or to HLSL");
    try expectRefused(
        \\attribute vec2 fluxion_thing : 0;
        \\vertex { position = vec4(fluxion_thing, 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "the emitter's, not yours");
    try expectRefused(
        \\attribute vec2 vec3 : 0;
        \\vertex { position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "is a type");
    // A local too: HLSL's `line` is a primitive's name, and `fxc` stops at it.
    try expectRefused(
        \\vertex { position = vec4(1.0); }
        \\fragment { float line = 0.5; target = vec4(line); }
    , "means something to GLSL or to HLSL");
}

test "every word a target keeps is refused as a name, wherever it is declared" {
    // `packed` is a word GLSL 3.30 keeps for later: a driver refuses it,
    // though the reference compiler lets it by. The rest are the same kind
    // of word, of one target or another: GLSL's for later, ES's `patch`,
    // HLSL's C++ heritage, a built-in GLSL ES will not have redeclared, a
    // function the HLSL emitter writes, a numbered type of each, and a name
    // with two underscores in a row.
    const words = [_][]const u8{ "packed", "filter", "common", "active", "resource", "patch", "goto", "class", "union", "template", "namespace", "round", "all", "lerp", "frac", "dFdx", "clip", "dvec3", "float2x3", "min16float4", "sampler2DMS", "isamplerCube", "Texture2D", "a__b" };
    for (words) |word| {
        inline for (.{
            \\vertex {{ position = vec4(1.0); }}
            \\fragment {{ float {s} = 0.5; target = vec4({s}); }}
            ,
            \\const float {s} = 0.5;
            \\vertex {{ position = vec4(1.0); }}
            \\fragment {{ target = vec4({s}); }}
            ,
            \\float {s}(float x) {{ return x; }}
            \\vertex {{ position = vec4(1.0); }}
            \\fragment {{ target = vec4({s}(0.5)); }}
        }) |shape| {
            var source: [256]u8 = undefined;
            const text = try std.mem.print(&source, shape, .{ word, word });
            const wanted = if (std.mem.find(u8, word, "__") != null) "two underscores in a row" else "means something to GLSL or to HLSL";
            try expectRefused(text, wanted);
        }
    }
}

test "a name only like a word a target keeps is a name" {
    // A built-in every target lets a shader hide, and words with a kept
    // word inside them.
    for ([_][]const u8{ "noise", "dst", "lit", "packedColor", "samplerIndex", "imageCount", "vec5", "mat2x5", "float5", "a_b" }) |word| {
        var source: [256]u8 = undefined;
        const text = try std.mem.print(&source,
            \\vertex {{ position = vec4(1.0); }}
            \\fragment {{ float {s} = 0.5; target = vec4({s}); }}
        , .{ word, word });
        var log: std.Io.Writer.Allocating = .init(testing.allocator);
        defer log.deinit();
        var compiled = shader.compile(testing.allocator, text, &log.writer) catch |err| {
            std.debug.print("\n`{s}` was refused:\n{s}\n", .{ word, log.written() });
            return err;
        };
        compiled.deinit();
    }
}

test "a precision is not a name" {
    // Keywords in both GLSLs, and written at the top of every ES stage - so
    // a variable called one would be a driver's complaint about the header
    // rather than this library's about the line that caused it.
    for ([_][]const u8{ "lowp", "mediump", "highp" }) |word| {
        var source: [128]u8 = undefined;
        const text = try std.mem.print(&source,
            \\attribute vec2 {s} : 0;
            \\vertex {{ position = vec4({s}, 0.0, 1.0); }}
            \\fragment {{ target = vec4(1.0); }}
        , .{ word, word });
        try expectRefused(text, "means something to GLSL or to HLSL");
    }
}

test "two things cannot share a slot, or a name" {
    try expectRefused(
        \\attribute vec2 a : 0;
        \\attribute vec2 b : 0;
        \\vertex { position = vec4(a + b, 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "share slot 0");
    try expectRefused(
        \\attribute vec2 a : 0;
        \\varying vec2 a;
        \\vertex { a = vec2(0.0); position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "declared twice");
}

test "a call has to match what it calls" {
    try expectRefused(
        \\vertex { position = vec4(dot(vec2(1.0)), 0.0, 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "takes 2 arguments, and this passes 1");
    try expectRefused(
        \\vec2 twice(vec2 v) { return v * 2.0; }
        \\vertex { position = vec4(twice(vec2(1.0), 3.0), 0.0, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "takes 1 argument, and this passes 2");
    try expectRefused(
        \\texture2d atlas : 0;
        \\vertex { position = vec4(1.0); }
        \\fragment { target = sample(atlas, 1.0); }
    , "the coordinate is float, and a vec2 was wanted");
}

test "every mistake in a shader is reported, not just the first" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    const result = shader.compile(testing.allocator,
        \\vertex {
        \\    position = missing_one;
        \\    float x = missing_two;
        \\    float y = missing_three;
        \\}
        \\fragment { target = vec4(1.0); }
    , &log.writer);
    try testing.expectError(shader.Error.CompileFailed, result);

    try expectContains(log.written(), "missing_one");
    try expectContains(log.written(), "missing_two");
    try expectContains(log.written(), "missing_three");
    // And each one is on its own line, with a caret under it.
    try testing.expectEqual(@as(usize, 3), std.mem.count(u8, log.written(), "^"));
}

test "a lexical mistake is a message, not a crash" {
    try expectRefused("vertex { float x = 1.2.3; }", "not a number");
    try expectRefused("vertex { float x = 1 # 2; }", "not part of anything");
    try expectRefused("vertex { /* forever", "reaches the end of the source");
}

test "the shader in the module comment compiles" {
    var module = try build(
        \\attribute vec2 corner : 0;
        \\varying vec2 uv;
        \\uniform Frame : 0 { mat4 projection; }
        \\texture2d atlas : 0;
        \\
        \\vertex {
        \\    uv = corner;
        \\    position = projection * vec4(corner, 0.0, 1.0);
        \\}
        \\
        \\fragment {
        \\    target = sample(atlas, uv);
        \\}
    );
    defer module.deinit();
    try testing.expect(module.glsl.vertex.len > 0);
    try testing.expect(module.glsl_es.vertex.len > 0);
    try testing.expect(module.hlsl.fragment.len > 0);
}

test "a field says what it holds until the program says otherwise" {
    var module = try build(
        \\uniform Look : 0 {
        \\    float strength = 0.5;
        \\    int steps = 3;
        \\    vec2 offset = vec2(-1, 2.5);
        \\    vec4 tint = vec4(1.0);
        \\    float spare = -2;
        \\    mat4 projection;
        \\}
        \\vertex { position = projection * vec4(offset, float(steps), strength + spare); }
        \\fragment { target = tint; }
    );
    defer module.deinit();

    const look = module.blocks[0];
    try testing.expectEqualSlices(f32, &.{0.5}, look.fields[0].default.?);
    try testing.expectEqualSlices(f32, &.{3}, look.fields[1].default.?);
    try testing.expectEqualSlices(f32, &.{ -1, 2.5 }, look.fields[2].default.?);
    // One number fills the vector, as it does in a shader.
    try testing.expectEqualSlices(f32, &.{ 1, 1, 1, 1 }, look.fields[3].default.?);
    try testing.expectEqualSlices(f32, &.{-2}, look.fields[4].default.?);
    try testing.expectEqual(@as(?[]const f32, null), look.fields[5].default);

    // Nothing of it is written out: a block has nowhere to keep it.
    try testing.expect(std.mem.find(u8, module.glsl.vertex, "0.5") == null);
    try testing.expect(std.mem.find(u8, module.hlsl.fragment, "0.5") == null);
}

test "a field's first value is numbers of its own type" {
    try expectRefused(
        \\uniform Look : 0 { float strength = sin(1.0); }
        \\vertex { position = vec4(strength); }
        \\fragment { target = vec4(1.0); }
    , "written in numbers - a float of them");
    try expectRefused(
        \\uniform Look : 0 { vec3 tint = vec4(1.0); }
        \\vertex { position = vec4(tint, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "this is vec4, and the field is vec3");
    try expectRefused(
        \\uniform Look : 0 { vec3 tint = vec3(1.0, 2.0); }
        \\vertex { position = vec4(tint, 1.0); }
        \\fragment { target = vec4(1.0); }
    , "written in numbers - a vec3 of them");
    try expectRefused(
        \\uniform Look : 0 { mat4 m = 1.0; }
        \\vertex { position = m * vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "a matrix field has no first value");
}

test "what the parser refuses, and what it says" {
    try expectRefused("vertex { position = ; }", "expected a value");
    try expectRefused("vertex { position = vec4(1.0) }", "expected `;`");
    try expectRefused("attribute vec2 corner : ;", "expected a number");
    try expectRefused("attribute vec2 corner : 0.5;", "whole number");
    try expectRefused("attribute nonsense corner : 0;", "expected a type");
    try expectRefused("vec4 loose;", "has to be `const`");
    try expectRefused("nonsense;", "not a type");
    try expectRefused("vertex { } vertex { }", "a second vertex stage");
    try expectRefused("uniform Frame : 0 { mat4 m;", "never closed");
    try expectRefused("vertex { float x = 1.0; ", "never closed");
    try expectRefused("vertex { 1.0 + 2.0; }", "not a statement");
    try expectRefused("vertex { for (i = 0; i < 4; i += 1) { } }", "declaring its counter");
    try expectRefused("vertex { for (int i = 0; i < 4; i) { } }", "not a statement");
    try expectRefused("vertex { for (int i = 0; i < 4; nothing()) { } }", "assigns to its counter");
    try expectRefused("vertex { [x] = 1.0; }", "only as a loop's attribute");
    try expectRefused("vertex { [[fast]] for (int i = 0; i < 4; i += 1) { } }", "`fast` is not a loop's attribute");
    try expectRefused("vertex { [[unroll]] position = vec4(1.0); }", "said of a `for` or a `while`");
    try expectRefused("vertex { [[unroll] for (int i = 0; i < 4; i += 1) { } }", "expected `]`");
}

/// Everything said about a source, `line:column: what`, one to a line.
fn expectMistakes(source: []const u8, expected: []const u8) !void {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    try testing.expectError(shader.Error.CompileFailed, shader.compile(testing.allocator, source, &log.writer));
    var said: std.ArrayList(u8) = .empty;
    defer said.deinit(testing.allocator);
    var lines = std.mem.splitScalar(u8, log.written(), '\n');
    while (lines.next()) |line| {
        if (line.len == 0 or line[0] == ' ') continue;
        try said.appendSlice(testing.allocator, line);
        try said.append(testing.allocator, '\n');
    }
    try testing.expectEqualStrings(expected, said.items);
}

test "every mistake is said, and what stands between them is read" {
    // Statements: each its own mistake; what the broken ones declare is not missed.
    try expectMistakes(
        \\vertex {
        \\    float a = ;
        \\    vec2 b = vec2(a, 1.0;
        \\    float c = b.x + nothing;
        \\    position = vec4(b, c, 1.0)
        \\    c = 2.0;
        \\}
        \\fragment {
        \\    if (uv.x > ) { target = missing; } else { float d = 1.0 +; }
        \\    for (int i = 0 i < 4; i += 1) { target = vec4(i, vec2(1.0)); }
        \\    while { discard }
        \\    target = vec4(1.0);
        \\}
    ,
        \\2:15: expected a value, found `;`
        \\3:25: expected `)`, found `;`
        \\6:5: expected `;`, found a name
        \\9:16: expected a value, found `)`
        \\9:62: expected a value, found `;`
        \\10:20: expected `;`, found a name
        \\11:11: expected `(`, found `{`
        \\11:21: expected `;`, found `}`
        \\4:21: `nothing` is not anything this shader declared
        \\9:29: `missing` is not anything this shader declared
        \\10:51: this part is int, and a float was wanted
        \\10:46: `vec4` wants 4 components, and this gives 3
        \\
    );
    // Declarations: what is broken in one is not said again of what uses it.
    try expectMistakes(
        \\attribute vec2 corner : x;
        \\attribute vec2 other
        \\varying nonsense uv;
        \\uniform Frame : 0 {
        \\    mat4 ;
        \\    float strength = 0.5
        \\    vec4 [2] tint;
        \\    vec4 colour;
        \\}
        \\struct Particle { vec3 place; float age[2]; float life; }
        \\readonly buffer Particle particles : 0;
        \\vec4 shade(vec2 at, float) { return wrong(at); }
        \\float half_of(float x) { return x * strength * colour; }
        \\vertex { position = vec4(corner + other, particles[0].age, 1.0); }
        \\fragment { target = shade(uv) * tint * unknown; }
        \\fragment { }
    ,
        \\1:25: expected a number, found a name
        \\3:1: expected `;`, found `varying`
        \\3:9: expected a type, found a name that is not one
        \\5:10: expected a name, found `;`
        \\7:5: expected `;`, found a name
        \\7:10: expected a name, found `[`
        \\10:40: a struct's field is one value: HLSL and SPIR-V lay an array in a struct out differently
        \\12:26: expected a name, found `)`
        \\16:1: a second fragment stage; there is one of each
        \\13:46: this return is vec4, and a float was wanted
        \\15:40: `unknown` is not anything this shader declared
        \\
    );
}

test "a brace left out or one too many is said once, where it is" {
    const stages = "vertex { position = shade(vec2(0.0)); }\nfragment { target = vec4(1.0); }\n";
    try expectMistakes("float half_of(float x) {\n    if (x > 1.0) { return 1.0;\n    return x;\n}\nvec4 shade(vec2 at) { return vec4(at, at); }\n" ++ stages,
        \\1:24: this block was never closed
        \\
    );
    try expectMistakes("vec4 shade(vec2 at) {\n    for (int i = 0; i < 4; i += 1) {\n        at += at;\n    return vec4(at, at);\n}\n" ++ stages,
        \\1:21: this block was never closed
        \\
    );
    try expectMistakes("vec4 shade(vec2 at) {\n    if (at.x > 1.0) { at = at; } }\n    at += at;\n    return vec4(at, at);\n}\n" ++ stages ++ "vertex { }\n",
        \\3:5: `at` is not a type, and nothing else may start a declaration
        \\8:1: a second vertex stage; there is one of each
        \\
    );
    try expectMistakes("uniform Frame {\n    vec4 tint;\nvec4 shade(vec2 at) { return tint; }\n" ++ stages,
        \\1:1: this uniform block was never closed
        \\
    );
}

test "a brace left out at the start is said once, and what it opens is read" {
    try expectMistakes("float half_of(float x)\n    return x * wrong;\n}\nuniform Frame {\n    vec4 tint;\nconst float pi = 3.14;\nvertex\n    position = tint * half_of(pi);\n}\nfragment { target = nothing; }\n",
        \\2:5: expected `{`, found `return`
        \\4:1: this uniform block was never closed
        \\8:5: expected `{`, found a name
        \\2:16: `wrong` is not anything this shader declared
        \\10:21: `nothing` is not anything this shader declared
        \\
    );
    try expectMistakes("float half_of(float x);\nvertex { position = vec4(1.0); }\nfragment { target = nothing; }\n",
        \\1:23: expected `{`, found `;`
        \\3:21: `nothing` is not anything this shader declared
        \\
    );
}

test "what is no token at all is said, each of them, and the rest is read" {
    try expectMistakes("vertex {\n    float a = 1.2.3;\n    float b = a @ 2.0;\n    position = vec4(\"four\");\n    float caf\xc3\xa9 = b + nothing;\n}\nfragment { target = \"red; }\n/* and so on",
        \\2:15: this is not a number
        \\3:17: this is not part of anything the language has
        \\5:14: this is not part of anything the language has
        \\7:21: this text reaches the end of its line: it ends with a `"`
        \\8:1: this comment reaches the end of the source
        \\4:21: expected a value, found a text in quotes
        \\
    );
}

test "a hint that cannot be read is said to be, and what it is said of is read" {
    const rest = "\nvertex { position = vec4(corner, 0.0, 1.0); }\nfragment { target = nothing; }\n";
    const nothing = "3:21: `nothing` is not anything this shader declared\n";
    try expectMistakes("[[range(0, )]] attribute vec2 corner;" ++ rest, "1:12: a hint is told a number, a text in quotes or a word, and this is `)`\n" ++ nothing);
    try expectMistakes("[[range(0, 1) attribute vec2 corner;" ++ rest, "1:15: expected `]`, found `attribute`\n" ++ nothing);
    try expectMistakes("[[]] attribute vec2 corner;" ++ rest, "1:3: expected the name of a hint, found `]`\n" ++ nothing);
    try expectMistakes("[srgb] attribute vec2 corner;" ++ rest, "1:2: expected `[`, found a name\n" ++ nothing);
    try expectMistakes("[[name(\"a\\qb\")]] attribute vec2 corner;" ++ rest, "1:10: a `\\` in a text is followed by `n`, for a line's end, by `\"` or by another `\\`\n" ++ nothing);
    try expectRefused("[[srgb]] varying vec2 uv;", "1:3: a hint is for who reads the module, and a varying is not in one");
}

test "the longest shader of mistakes ends, and so does one cut short anywhere" {
    // More than anybody reads: the first of them, and then it stops.
    const line = "attribute ;\n";
    const lines: [5000][line.len]u8 = @splat(line.*);
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    try testing.expectError(shader.Error.CompileFailed, shader.compile(testing.allocator, std.mem.asBytes(&lines), &log.writer));
    try testing.expectEqual(@as(usize, 64), std.mem.count(u8, log.written(), "expected a type"));

    // Every tenth byte or so of the newest shaders: cut there, and one byte of it another.
    for (@import("corpus.zig").modern) |each| {
        const text = try testing.allocator.dupe(u8, each.source);
        defer testing.allocator.free(text);
        const bytes = "{}()[];\"/*=,x0@\n";
        var at: usize = 0;
        while (at < text.len) : (at += 11) {
            log.clearRetainingCapacity();
            for ([_][]const u8{ text[0..at], text }, [_]u8{ text[at], bytes[at % bytes.len] }) |source, byte| {
                const was = text[at];
                text[at] = byte;
                defer text[at] = was;
                if (shader.compileWith(testing.allocator, source, &log.writer, .{ .targets = .{} })) |compiled| {
                    var module = compiled;
                    module.deinit();
                } else |err| try testing.expectEqual(shader.Error.CompileFailed, err);
            }
        }
    }
}

test "a message points at the line and the column, with the line under it" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    try testing.expectError(shader.Error.CompileFailed, shader.compile(testing.allocator,
        \\vertex {
        \\    position = nonsense;
        \\}
        \\fragment { target = vec4(1.0); }
    , &log.writer));
    try testing.expect(std.mem.startsWith(u8, log.written(),
        \\2:16: `nonsense` is not anything this shader declared
        \\        position = nonsense;
        \\                   ^
        \\
    ));
}

test "a log with no room left loses the message rather than the compile" {
    var buffer: [8]u8 = undefined;
    var writer: std.Io.Writer = .fixed(&buffer);
    try testing.expectError(shader.Error.CompileFailed, shader.compile(testing.allocator, "vertex { position = ; }", &writer));
}

test "messages are kept as data too" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const found = try shader.problems(testing.allocator, arena.allocator(), "vertex {\n  position = nonsense;\n}\n");
    try testing.expect(found.len >= 1);
    try testing.expectEqual(@as(u32, 2), found[0].line);
    try testing.expectEqual(@as(u32, 14), found[0].column);
    try testing.expectEqualStrings("`nonsense` is not anything this shader declared", found[0].message);
    try testing.expectEqual(@as(usize, 0), (try shader.problems(testing.allocator, arena.allocator(), sprites)).len);
}

test "a hint changes nothing, and a slot left out is as one written" {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const hinted: []const u8 = @embedFile("corpus/hints.fxs");
    var plain = hinted;
    for ([_][2][]const u8{
        .{ "[[layout(\"position\")]] ", "" },
        .{ "vec2 corner;", "vec2 corner : 0;" },
        .{ "[[group(\"Surface\")]]\n", "" },
        .{ "Look {", "Look : 0 {" },
        .{ "    [[range(0, 0.5), name(\"Rough \\\"ness\\\"\")]]\n    [[order(-1)]] ", "    " },
        .{ "[[color]] ", "" },
        .{ "[[srgb, default(white)]] texture2d picture;", "texture2d picture : 0;" },
        .{ "[[node]] ", "" },
        .{ "[[name(\"Where\")]] ", "" },
        .{ "[[once(true)]]\n", "" },
    }) |change| {
        try testing.expect(std.mem.find(u8, plain, change[0]) != null);
        plain = try std.mem.replaceOwned(u8, arena.allocator(), plain, change[0], change[1]);
    }
    // The loop's own word is all that is left of them.
    try testing.expectEqual(@as(usize, 1), std.mem.count(u8, plain, "[["));
    var with = try build(hinted);
    defer with.deinit();
    var without = try build(plain);
    defer without.deinit();
    try testing.expectEqualStrings(without.glsl.vertex, with.glsl.vertex);
    try testing.expectEqualStrings(without.glsl_es.fragment, with.glsl_es.fragment);
    try testing.expectEqualStrings(without.hlsl.fragment, with.hlsl.fragment);
    try testing.expectEqualSlices(u32, without.spirv.vertex, with.spirv.vertex);
    try testing.expectEqualSlices(u32, without.spirv.fragment, with.spirv.fragment);
}

test "a comment is read the same with a carriage return at the end of its lines" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    const source = try std.mem.replaceOwned(u8, testing.allocator, @embedFile("corpus/hints.fxs"), "\n", "\r\n");
    defer testing.allocator.free(source);
    var module = try shader.compileWith(testing.allocator, source, &log.writer, .{ .describe = true });
    defer module.deinit();
    try testing.expectEqualStrings("How rough it is.\nNot below 0.", module.blocks[0].fields[0].about.comment);
    try testing.expectEqualStrings("", module.blocks[0].fields[1].about.comment);
    try testing.expectEqualStrings("How it is lit.", module.functions[0].about.comment);
    try testing.expectEqual(@as(u32, 14), module.blocks[0].fields[0].about.place.line);
}

test "a source of functions compiles as a library, and as a shader does not" {
    const source = "texture2d picture;\nprivate vec4 coat;\nfloat half_of(float x) { return x * 0.5; }\n";
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = try shader.compileWith(testing.allocator, source, &log.writer, .{ .library = true, .describe = true });
    defer module.deinit();
    try testing.expectEqual(@as(usize, 1), module.functions.len);
    try testing.expectEqualStrings("float half_of(float x) { return x * 0.5; }", source[module.functions[0].source_offset..][0..module.functions[0].source_length]);
    try testing.expectEqualStrings("", module.glsl.vertex);
    try expectRefused(source, "there is no vertex stage");
    // What is wrong in a function is wrong in a library too.
    try testing.expectError(shader.Error.CompileFailed, shader.compileWith(testing.allocator, "float half_of(float x) { return y; }", &log.writer, .{ .library = true }));
}

test "what is said of a declaration comes with it: its hints, its comment and its place" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var module = try shader.compileWith(testing.allocator, @embedFile("corpus/hints.fxs"), &log.writer, .{ .describe = true });
    defer module.deinit();
    const roughness = module.blocks[0].fields[0].about;
    try testing.expectEqualStrings("How rough it is.\nNot below 0.", roughness.comment);
    try testing.expectEqual(@as(f32, 0.5), roughness.hint("range").?.arguments[1].number);
    try testing.expectEqualStrings("Rough \"ness\"", roughness.hint("name").?.arguments[0].text);
    try testing.expectEqual(@as(?shader.Hint, null), roughness.hint("nothing"));
    try testing.expectEqualStrings("white", module.textures[0].about.hint("default").?.arguments[0].text);
    try testing.expectEqualStrings("once", module.about_stages[@backingInt(shader.Stage.fragment)].hints[0].name);
    try testing.expectEqual(@as(usize, 1), module.functions.len);
    const shade = module.functions[0];
    try testing.expectEqualStrings("shade", shade.name);
    try testing.expectEqual(shader.Type.vec2, shade.parameters[0].ty);
    try testing.expectEqualStrings("name", shade.parameters[0].about.hints[0].name);
}
