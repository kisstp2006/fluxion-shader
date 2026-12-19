// SPDX-License-Identifier: MIT OR Apache-2.0

//! The compute, task and mesh stages, and what they bind: buffers, images,
//! shared memory, the payload and tables. What each target says of them,
//! what the module says about them, and what is refused and why.
//!
//! The shaders are the modern corpus's (`corpus/*.fxs`), which
//! `spirv_test.zig` holds to the tools; these read what came out.

const std = @import("std");
const testing = std.testing;

const shader = @import("root.zig");
const corpus = @import("corpus.zig");
const toolchain = @import("toolchain.zig");
const op = shader.spirv.op;

fn source(name: []const u8) []const u8 {
    for (corpus.modern) |entry| {
        if (std.mem.eql(u8, entry.name, name)) return entry.source;
    }
    unreachable;
}

fn compileModern(text: []const u8, targets: shader.target.Set) !shader.Module {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    return shader.compileWith(testing.allocator, text, &log.writer, .{ .targets = targets, .dxc_directory = toolchain.dxcDirectory() }) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
}

/// Compile with `targets` something that should not, and check what it
/// complained about.
fn expectRefusedBy(text: []const u8, targets: shader.target.Set, wanted: []const u8) !void {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    if (shader.compileWith(testing.allocator, text, &log.writer, .{ .targets = targets })) |*compiled| {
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

fn expectRefused(text: []const u8, wanted: []const u8) !void {
    return expectRefusedBy(text, .modern, wanted);
}

fn expectContains(haystack: []const u8, needle: []const u8) !void {
    if (std.mem.find(u8, haystack, needle) == null) {
        std.debug.print("\nexpected `{s}` in:\n{s}\n", .{ needle, haystack });
        return error.TestUnexpectedResult;
    }
}

/// HLSL 6.6 and SPIR-V, and HLSL 5.0, which says a compute stage too.
const compute_targets: shader.target.Set = shader.target.Set.modern.with(.hlsl_50);

test "a compute stage says how large its groups are, and lays out its buffers under std430" {
    var module = try compileModern(source("particles"), compute_targets);
    defer module.deinit();
    try testing.expect(module.has(.compute));
    try testing.expect(!module.has(.vertex) and !module.has(.fragment));
    try testing.expectEqual([3]u32{ 64, 1, 1 }, module.groups[@backingInt(shader.Stage.compute)]);
    try testing.expectEqual(@as(u32, op.version_1_5), module.spirv_version);

    const particles = module.buffer("particles").?;
    try testing.expect(particles.writable and !particles.bindless);
    try testing.expectEqual(@as(?shader.Type, null), particles.ty);
    try testing.expectEqualStrings("Particle", particles.struct_name);
    try testing.expectEqual(@as(u32, 48), particles.stride);
    const offsets = [_]u32{ 0, 16, 32, 36 };
    for (particles.fields, offsets) |field, offset| try testing.expectEqual(offset, field.offset);
    const forces = module.buffer("forces").?;
    try testing.expect(!forces.writable);
    try testing.expectEqual(@as(?shader.Type, .vec4), forces.ty);
    try testing.expectEqual(@as(u32, 16), forces.stride);

    const hlsl = module.output(.hlsl_66).text;
    try testing.expectEqualStrings("", hlsl.vertex);
    try expectContains(hlsl.compute, "[numthreads(64, 1, 1)]");
    // Every buffer is raw bytes at its storage slot, read and written at the
    // std430 offsets: a readonly one too, as the rhi binds it as storage.
    try expectContains(hlsl.compute, "RWByteAddressBuffer particles : register(u0);");
    try expectContains(hlsl.compute, "RWByteAddressBuffer forces : register(u1);");
    try expectContains(hlsl.compute, "asfloat(forces.Load4((uint)((index % fluxion_length_forces())) * 16u))");
    try expectContains(hlsl.compute, "particles.Store((uint)(index) * 48u + 36u, asuint(");
    try expectContains(module.hlsl.compute, "[numthreads(64, 1, 1)]");
    const words = module.output(.spirv_vulkan).words;
    try testing.expectEqual(op.version_1_5, words.compute[1]);
    try testing.expectEqual(@as(usize, 0), words.vertex.len);
}

test "a buffer keeps a bool as a word and a mat2's and a mat3's columns at std430's stride" {
    var module = try compileModern(source("joints"), compute_targets);
    defer module.deinit();
    // turn, a mat3 at 0; visible, a word at 48; squash, a mat2 at 56, 8 bytes
    // a column; weight at 72; 80 bytes a joint.
    const joints = module.buffer("joints").?;
    try testing.expectEqual(@as(u32, 80), joints.stride);
    const offsets = [_]u32{ 0, 48, 56, 72 };
    for (joints.fields, offsets) |field, offset| try testing.expectEqual(offset, field.offset);
    try testing.expectEqual(@as(u32, 16), module.buffer("squashes").?.stride);
    try testing.expectEqual(@as(u32, 48), module.buffer("turns").?.stride);
    try testing.expectEqual(@as(u32, 4), module.buffer("flags").?.stride);

    for ([_][]const u8{ module.output(.hlsl_50).text.compute, module.output(.hlsl_66).text.compute }) |hlsl| {
        try expectContains(hlsl, "return transpose(float2x2(asfloat(buffer.Load2(at)), asfloat(buffer.Load2(at + 8u))));");
        try expectContains(hlsl, "buffer.Store3(at + 32u, asuint(columns[2]));");
        try expectContains(hlsl, "(joints.Load((uint)(index) * 80u + 48u) != 0u)");
        try expectContains(hlsl, "fluxion_load_mat2(joints, (uint)(index) * 80u + 56u)");
        try expectContains(hlsl, "flags.Store((uint)(index) * 4u, (uint)((!(flags.Load((uint)(index) * 4u) != 0u))));");
        // A mat4's helpers are only for a shader that holds one.
        try testing.expect(std.mem.find(u8, hlsl, "fluxion_load_mat4") == null);
    }
}

test "a mesh stage says what it writes at most, and a task stage what it hands over" {
    var module = try compileModern(source("meshlets"), .modern);
    defer module.deinit();
    try testing.expect(module.has(.task) and module.has(.mesh) and module.has(.fragment));
    try testing.expect(!module.has(.vertex));
    try testing.expectEqual([3]u32{ 32, 1, 1 }, module.groups[@backingInt(shader.Stage.task)]);
    try testing.expectEqual(@as(u32, 64), module.mesh.vertices);
    try testing.expectEqual(@as(u32, 124), module.mesh.primitives);
    try testing.expect(module.mesh.topology == .triangles);
    try testing.expectEqual(@as(u32, 128), module.payload_bytes);

    const hlsl = module.output(.hlsl_66).text;
    try expectContains(hlsl.task, "DispatchMesh(WaveActiveCountBits(visible), 1u, 1u, fluxion_payload);");
    try expectContains(hlsl.mesh, "[outputtopology(\"triangle\")]");
    try expectContains(hlsl.mesh, "out indices uint3 fluxion_indices[124]");
    try expectContains(hlsl.mesh, "bool fluxion_cull : SV_CullPrimitive;");

    var lines = try compileModern(source("mesh lines"), .modern);
    defer lines.deinit();
    try testing.expect(lines.mesh.topology == .lines);
    try testing.expectEqual(@as(u32, 128), lines.shared_bytes);
    try expectContains(lines.output(.hlsl_66).text.mesh, "[outputtopology(\"line\")]");
}

test "an image says what it holds, and a table that it is one" {
    var images = try compileModern(source("images"), .modern);
    defer images.deinit();
    const formats = [_]shader.ImageFormat{ .rgba16f, .r32ui, .r32f, .rg16f };
    const types = [_]shader.Type{ .image2d, .image2d, .image3d, .image2d_array };
    for (images.images, formats, types, 0..) |image, format, ty, slot| {
        try testing.expectEqual(format, image.format);
        try testing.expectEqual(ty, image.ty);
        try testing.expectEqual(@as(u32, @intCast(slot)), image.slot);
    }
    // The images come after the eight storage buffers.
    try expectContains(images.output(.hlsl_66).text.compute, "RWTexture2DArray<float2> layers : register(u11);");

    var tables = try compileModern(source("bindless"), .modern);
    defer tables.deinit();
    try testing.expect(tables.textures[0].bindless and !tables.textures[0].sampler);
    try testing.expect(tables.textures[1].bindless and tables.textures[1].sampler);
    try testing.expect(!tables.buffers[0].bindless and !tables.buffers[0].writable);
    const fragment = tables.output(.hlsl_66).text.fragment;
    // The table is space 1: its textures from t0, its samplers from s0.
    try expectContains(fragment, "Texture2D pictures[] : register(t0, space1);");
    try expectContains(fragment, "SamplerState samplers[] : register(s0, space1);");
    try expectContains(fragment, "RWByteAddressBuffer materials : register(u0);");
    try expectContains(fragment, ".Sample(samplers[NonUniformResourceIndex(");
}

test "a shader of a vertex and a fragment stage alone is SPIR-V 1.0, and one with more is 1.5" {
    var classic = try compileModern(corpus.quad, .of(&.{.spirv_vulkan}));
    defer classic.deinit();
    try testing.expectEqual(op.version_1_0, classic.spirv.vertex[1]);
    try testing.expectEqual(op.version_1_0, classic.spirv_version);

    var pulling = try compileModern(source("vertex pulling"), .of(&.{.spirv_vulkan}));
    defer pulling.deinit();
    try testing.expectEqual(op.version_1_5, pulling.spirv.vertex[1]);
    try testing.expectEqual(op.version_1_5, pulling.spirv.fragment[1]);
}

test "DXIL is DXC's, compiled and signed, a container per stage" {
    if (toolchain.dxcDirectory() == null) {
        std.debug.print("\nDXC was not fetched: skipping\n", .{});
        return error.SkipZigTest;
    }
    var module = try compileModern(source("meshlets"), shader.target.Set.modern.with(.dxil));
    defer module.deinit();
    const dxil = module.output(.dxil).bytes;
    for ([_][]const u8{ dxil.task, dxil.mesh, dxil.fragment }) |container| {
        try testing.expectEqualStrings("DXBC", container[0..4]);
        // DXC leaves the digest zero when nothing signed it.
        try testing.expect(!std.mem.allEqual(u8, container[4..20], 0));
    }
    try testing.expectEqual(@as(usize, 0), dxil.vertex.len);
}

test "a target that cannot say a shader says so, at the first thing it cannot" {
    try expectRefusedBy(source("particles"), .of(&.{.glsl_330}), "the glsl_330 target cannot say a compute stage; hlsl_66, dxil and spirv_vulkan can");
    try expectRefusedBy(source("meshlets"), .of(&.{.glsl_es_300}), "the glsl_es_300 target cannot say a task stage");
    try expectRefusedBy(source("waves"), .of(&.{.hlsl_50}), "the hlsl_50 target cannot say a wave operation; hlsl_66, dxil and spirv_vulkan can");
    try expectRefusedBy(source("vertex pulling"), .of(&.{.hlsl_50}), "the hlsl_50 target cannot say a storage buffer outside a compute stage");
    try expectRefusedBy(source("bindless"), .of(&.{.hlsl_50}), "the hlsl_50 target cannot say a bindless table");
}

test "what a group shares is refused where there is no group" {
    try expectRefused(
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(0.0); }
        \\fragment { group_barrier(); target = vec4(uv, 0.0, 1.0); }
    , "`group_barrier` waits for the threads of a group, and the fragment stage has no group");
    try expectRefused(
        \\buffer uint counts : 0;
        \\compute(8) { uint seen = 1u + atomic_add(counts[0], 1u); counts[1] = seen; }
    , "`atomic_add` is a statement of its own, or the whole value of a declaration or of an `=`");
    try expectRefused(
        \\readonly buffer uint counts : 0;
        \\compute(8) { counts[0] = 1u; }
    , "`counts` is a readonly buffer; it cannot be written");
    try expectRefused(
        \\buffer vec3 normals : 0;
        \\compute(8) { normals[0] = vec3(1.0); }
    , "each vec3 of a buffer is sixteen bytes from the next under std430, not the twelve of an array of them on the CPU; use a vec4, or a struct");
    try expectRefused(
        \\image2d rgba8 picture : 0;
        \\compute(8, 8) { picture[ivec2(global_id.xy)].a = 1.0; }
    , "a texel of an image is written whole");
    try expectRefused(
        \\texture2d picture : 0;
        \\buffer vec4 colours : 0;
        \\compute(8) { colours[0] = sample(picture, vec2(0.5)); }
    , "`sample` takes a slope from the neighbouring pixels, and the compute stage has none");
}

test "the table is one range of textures and one of samplers, and a buffer a storage slot" {
    try expectRefused(
        \\texture2d pictures[] : 0;
        \\compute(8) { }
    , "the table has no slot: a shader has one table, of textures and of samplers, and `pictures[i]` picks from it");
    try expectRefused(
        \\texture2d pictures[];
        \\texture3d volumes[];
        \\compute(8) { }
    , "`volumes` is a second array of the table's textures; a shader declares one, as the table is one range of them");
    try expectRefused(
        \\sampler nearest : 0;
        \\compute(8) { }
    , "a sampler is the table's, `sampler nearest[];`: a texture bound to a slot brings its own");
    try expectRefused(
        \\readonly buffer vec4 colours[] : 0;
        \\compute(8) { }
    , "a buffer is bound to a slot of its own, and the table holds textures and samplers: put the elements of many in one buffer");
    try expectRefused(
        \\texture2d_shadow shadows[];
        \\compute(8) { }
    , "a texture2d_shadow is bound to a slot of its own");
    try expectRefused(
        \\texture2d pictures[];
        \\sampler samplers[];
        \\varying vec2 uv;
        \\vertex { uv = vec2(0.0); position = vec4(0.0); }
        \\fragment { target = sample(pictures[0], uv); }
    , "a texture of the table has no sampler of its own; `sample(texture2d(pictures[i], samplers[j]), ...)` reads it with one of the table's");
    try expectRefused(
        \\buffer uint counts : 8;
        \\compute(8) { counts[0] = 1u; }
    , "a buffer's slot is 0 to 7: there are 8 storage slots, and the images' come after them");
    try expectRefused(
        \\buffer uint counts : 0;
        \\readonly buffer uint limits : 0;
        \\compute(8) { counts[0] = limits[0]; }
    , "two buffers share slot 0: a readonly and a writable one are both bound as storage");
    try expectRefused(
        \\image2d rgba8 picture : 4;
        \\compute(8, 8) { picture[ivec2(global_id.xy)] = vec4(1.0); }
    , "an image's slot is 0 to 3");
}

test "the stages go together one way" {
    try expectRefused(
        \\buffer uint counts : 0;
        \\vertex { position = vec4(0.0); }
        \\fragment { target = vec4(1.0); }
        \\compute(8) { counts[0] = 1u; }
    , "a compute stage stands alone, and this shader has a vertex stage beside it");
    try expectRefused(
        \\payload uint chosen[4];
        \\task(4) { chosen[0] = 1u; }
        \\mesh(4) triangles(3, 1) { set_mesh_outputs(3u, 1u); position[0] = vec4(0.0); indices[0] = uvec3(0u, 1u, 2u); }
        \\fragment { target = vec4(1.0); }
    , "the task stage ends by handing its work to the mesh stage, once: `dispatch_mesh(x, y, z);`");
    try expectRefused(
        \\payload bool chosen;
        \\task(4) { chosen = true; dispatch_mesh(1u, 1u, 1u); }
        \\mesh(4) triangles(3, 1) { set_mesh_outputs(3u, 1u); position[0] = vec4(0.0); indices[0] = uvec3(0u, 1u, 2u); }
        \\fragment { target = vec4(1.0); }
    , "the payload holds numbers, and a bool has no size in SPIR-V to hand over; use a uint");
    try expectRefused(
        \\mesh(4) triangles(3, 1) { position[0] = vec4(0.0); indices[0] = uvec3(0u, 1u, 2u); }
        \\fragment { target = vec4(1.0); }
    , "the mesh stage never says how many vertices and primitives it writes");
    try expectRefused(
        \\compute(64, 64) { }
    , "a compute stage's group is at most 1024 threads");
}
