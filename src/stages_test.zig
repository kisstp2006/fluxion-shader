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

test "a shader that follows rays says so, and which raytree is bound where" {
    var module = try compileModern(source("rays"), .modern);
    defer module.deinit();
    try testing.expect(module.uses_rays);
    try testing.expectEqual(@as(usize, 1), module.raytrees.len);
    try testing.expectEqualStrings("world", module.raytrees[0].name);
    try testing.expectEqual(@as(u32, 0), module.raytrees[0].slot);
    try testing.expectEqual(op.version_1_5, module.spirv_version);

    var without = try compileModern(source("particles"), .modern);
    defer without.deinit();
    try testing.expect(!without.uses_rays);
    try testing.expectEqual(@as(usize, 0), without.raytrees.len);
}

test "a ray is HLSL's RayQuery, its raytree in a register space of its own" {
    var module = try compileModern(source("rays"), .modern);
    defer module.deinit();
    const hlsl = module.output(.hlsl_66).text.compute;
    try expectContains(hlsl, "RaytracingAccelerationStructure world : register(t0, space2);");
    try expectContains(hlsl, "Texture2D leaves : register(t0);");
    try expectContains(hlsl, "RayQuery<RAY_FLAG_NONE> ray;");
    try expectContains(hlsl, "ray.TraceRayInline(world, RAY_FLAG_NONE, 0xFFu, fluxion_ray(eye, 0.001, direction, far));");
    try expectContains(hlsl, "while (ray.Proceed()) {");
    try expectContains(hlsl, "((ray.CandidateInstanceID() + ray.CandidateGeometryIndex()) + ray.CandidatePrimitiveIndex())");
    try expectContains(hlsl, "(ray.CandidateTriangleRayT() < 1.0)");
    try expectContains(hlsl, "(ray.CandidateTriangleFrontFace() && solid(surface, ray.CandidateTriangleBarycentrics()))");
    try expectContains(hlsl, "ray.CommitNonOpaqueTriangleHit();");
    try expectContains(hlsl, "if ((ray.CommittedStatus() == COMMITTED_TRIANGLE_HIT)) {");
    try expectContains(hlsl, "((ray.CommittedInstanceID() + ray.CommittedGeometryIndex()) + ray.CommittedPrimitiveIndex())");
    try expectContains(hlsl, "between(surface, ray.CommittedTriangleBarycentrics())");
    try expectContains(hlsl, "(ray.CommittedTriangleFrontFace() ? ray.CommittedRayT() : 0.0)");

    var shadows = try compileModern(source("ray shadows"), .modern);
    defer shadows.deinit();
    const fragment = shadows.output(.hlsl_66).text.fragment;
    try expectContains(fragment, "world, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, 1u,");
    try expectContains(fragment, "world, RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_FRONT_FACING_TRIANGLES, 0x02u,");
}

/// `body` in a compute stage that has a raytree, a query and somewhere to write.
fn withRay(comptime body: []const u8) []const u8 {
    return "raytree world : 0;\nbuffer float found : 0;\ncompute(8) {\n    ray_query ray;\n    " ++ body ++ "\n}\n";
}
const begin = "ray_begin(ray, world, 1u, vec3(0.0), 0.0, vec3(0.0, 1.0, 0.0), 9.0); ";

test "a ray query is begun on every way to where it is read" {
    const accepted = [_][]const u8{
        withRay(begin ++ "while (ray_next(ray)) { if (candidate_distance(ray) > 1.0) { ray_accept(ray); } } found[0] = ray_distance(ray);"),
        withRay("if (global_id.x > 1u) { " ++ begin ++ "} else { " ++ begin ++ "} ray_next(ray); found[0] = ray_distance(ray);"),
        withRay("for (int i = 0; i < 4; i += 1) { " ++ begin ++ "if (ray_next(ray)) { ray_accept(ray); } found[i] = ray_distance(ray); }"),
        "raytree world : 0;\nbuffer float found : 0;\nfloat near(bool up) { ray_query ray; if (up) { " ++ begin ++
            "} else { return 0.0; } ray_next(ray); return ray_distance(ray); }\ncompute(8) { found[0] = near(true); }\n",
    };
    for (accepted) |text| {
        var module = try compileModern(text, .modern);
        module.deinit();
    }

    const not_begun = "`ray` is not begun on every way here: `ray_begin(ray, ...)` comes first";
    try expectRefused(withRay("ray_next(ray); " ++ begin ++ "found[0] = 1.0;"), not_begun);
    try expectRefused(withRay("if (global_id.x > 1u) { " ++ begin ++ "} found[0] = ray_distance(ray);"), not_begun);
    try expectRefused(withRay("while (found[0] > 1.0) { " ++ begin ++ "} found[0] = ray_met(ray) ? 1.0 : 0.0;"), not_begun);
    try expectRefused(withRay("for (int i = 0; i < 4; i += 1) { " ++ begin ++ "} ray_next(ray);"), not_begun);
    try expectRefused(withRay("ray_query other; " ++ begin ++ "found[0] = 1.0;"), "`other` is declared and never begun");
    try expectRefused("vertex { ray_query ray; position = vec4(0.0); }\nfragment { target = vec4(1.0); }", "`ray` is declared and never begun");
}

test "a candidate is there only where `ray_next` gave one" {
    const nowhere = "is about the candidate a ray is at, which it is inside `while (ray_next(ray)) { ... }`";
    try expectRefused(withRay(begin ++ "ray_accept(ray);"), "`ray_accept` " ++ nowhere);
    try expectRefused(withRay(begin ++ "while (ray_next(ray)) { } found[0] = candidate_distance(ray);"), "`candidate_distance` " ++ nowhere);
    try expectRefused(withRay(begin ++ "while (ray_next(ray)) { ray_next(ray); ray_accept(ray); }"), "`ray_accept` " ++ nowhere);
    try expectRefused(withRay(begin ++ "while (ray_next(ray)) { " ++ begin ++ "ray_accept(ray); }"), "`ray_accept` " ++ nowhere);
    try expectRefused(withRay(begin ++ "if (ray_next(ray)) { found[0] = 1.0; } else { ray_accept(ray); }"), "`ray_accept` " ++ nowhere);
    try expectRefused(withRay(begin ++ "while (ray_next(ray)) { for (int i = 0; i < 2; i += 1) { ray_accept(ray); ray_next(ray); } }"), "this loop starts at a ray's candidate and takes the ray on");
    const whole = "`ray_next` is the whole condition of a `while` or an `if`, or a statement of its own";
    try expectRefused(withRay(begin ++ "while (ray_next(ray) && found[0] > 1.0) { }"), whole);
    try expectRefused(withRay(begin ++ "bool more = ray_next(ray);"), whole);
    try expectRefused(withRay(begin ++ "bool kept = ray_accept(ray);"), "`ray_accept`");
}

test "a ray query is a local that goes nowhere, and a raytree is only what a ray is begun in" {
    const kept = "`ray` is a ray_query, which the `ray_` and `candidate_` functions take as their first argument, and which is not copied, passed or returned";
    try expectRefused(withRay("ray_query other = ray; " ++ begin), "a ray_query has no first value: it is declared, `ray_query other;`, and begun with `ray_begin`");
    try expectRefused(withRay("ray_query other; " ++ begin ++ "other = ray;"), kept);
    try expectRefused(withRay(begin ++ "found[0] = global_id.x > 1u ? ray : ray;"), kept);
    try expectRefused(withRay(begin ++ "found[0] = abs(ray);"), kept);
    try expectRefused("raytree world : 0;\nbuffer float found : 0;\nfloat far(float x) { return x; }\ncompute(8) { ray_query ray; " ++ begin ++ "found[0] = far(ray); }", kept);
    try expectRefused("raytree world : 0;\nfloat far(ray_query ray) { return 1.0; }\ncompute(8) { }", "a ray_query is not passed in: the function that follows the ray declares it");
    try expectRefused("raytree world : 0;\nfloat far(raytree tree) { return 1.0; }\ncompute(8) { }", "a raytree is not passed in: a function names the one the shader declared");
    try expectRefused("raytree world : 0;\nray_query far() { ray_query ray; return ray; }\ncompute(8) { }", "a function does not return a ray_query");
    try expectRefused("ray_query ray;\ncompute(8) { }", "a ray_query is a local: declare it in the stage or the function that follows the ray");
    try expectRefused("private ray_query ray;\ncompute(8) { }", "a private value is a number, a vector or a matrix, and this is ray_query");
    try expectRefused("shared ray_query rays[4];\ncompute(8) { }", "shared memory holds numbers, not ray_query");
    try expectRefused("buffer ray_query rays : 0;\ncompute(8) { }", "a buffer holds numbers, not ray_query");
    try expectRefused("struct Kept { ray_query ray; }\nbuffer Kept rays : 0;\ncompute(8) { }", "a struct in a buffer holds numbers, not ray_query");
    try expectRefused("uniform Kept : 0 { raytree tree; }\ncompute(8) { }", "a uniform block holds numbers, not raytree");
    try expectRefused("const raytree tree = 1.0;\ncompute(8) { }", "a raytree is not a constant");
    try expectRefused("attribute raytree tree : 0;\nvertex { position = vec4(0.0); }\nfragment { target = vec4(1.0); }", "an attribute cannot be raytree");
    try expectRefused("varying ray_query ray;\nvertex { position = vec4(0.0); }\nfragment { target = vec4(1.0); }", "a varying is a float or a vector, not ray_query");
    try expectRefused(withRay("ray_query rays[4];"), "expected");
    try expectRefused(withRay("raytree tree; " ++ begin), "a local cannot be raytree");
    try expectRefused(withRay("ray_begin(ray, ray, 1u, vec3(0.0), 0.0, vec3(1.0), 9.0);"), "`ray_begin` follows a ray through a raytree the shader declares, `raytree world : 0;`, and this is not one");
    try expectRefused(withRay(begin ++ "found[0] = world;"), "`world` is a raytree, and only `ray_begin` takes one, as its second argument");
    try expectRefused(withRay(begin ++ "found[0] = ray_distance(world);"), "a ray is followed in a local declared for it, `ray_query ray;`, and this is not one");
    try expectRefused("raytree worlds[];\ncompute(8) { }", "`worlds` is bound to a slot of its own: the table holds textures and samplers");
}

test "a raytree has one slot, and a ray is begun in it" {
    try expectRefused("raytree world : 1;\ncompute(8) { }", "a raytree's slot is 0: a shader follows its rays through one");
    try expectRefused("raytree world : 0;\nraytree other : 0;\ncompute(8) { }", "a second raytree; a shader follows its rays through one");
    try expectRefused("raytree world : 0;\ncompute(8) { }", "`world` is declared and no ray is begun in it");
}

test "a stage has as many ray queries as it can keep track of, and no more" {
    comptime var many: []const u8 = "";
    inline for (0..32) |i| many = many ++ std.fmt.comptimePrint("ray_query r{d}; ray_begin(r{d}, world, 1u, vec3(0.0), 0.0, vec3(1.0), 9.0); ", .{ i, i });
    var module = try compileModern("raytree world : 0;\ncompute(8) { " ++ many ++ "}", .modern);
    module.deinit();
    try expectRefused("raytree world : 0;\ncompute(8) { " ++ many ++ "ray_query ray; }", "a stage or a function has at most 32 ray queries");
}

test "what a ray is begun with is what `ray_begin` takes" {
    const start = "ray_begin(ray, world, 1u, vec3(0.0), 0.0, vec3(1.0), 9.0";
    try expectRefused(withRay(start ++ ", ray_first_hit | 4u);"), "how a ray is followed is said with `ray_first_hit`");
    try expectRefused(withRay(start ++ ", ray_all_solid | ray_all_candidates);"), "every triangle is solid or every one is a candidate, not both");
    try expectRefused(withRay(start ++ ", ray_skip_back | ray_skip_front);"), "a ray that skips the back and the front of every triangle meets none");
    try expectRefused(withRay("ray_begin(ray, world, 1u);"), "takes 7 arguments, or 8 with how the ray is followed, and this passes 3");
    try expectRefused(withRay("ray_begin(ray, world, 1.0, vec3(0.0), 0.0, vec3(1.0), 9.0);"), "the mask is float, and a uint was wanted");
    try expectRefused(withRay("ray_begin(ray, world, 1u, 0.0, 0.0, vec3(1.0), 9.0);"), "where the ray starts is float, and a vec3 was wanted");
    try expectRefused(withRay(begin ++ "ray_met(ray, 1);"), "`ray_met` takes 1 argument, and this passes 2");
    try expectRefused("raytree RayDesc : 0;\ncompute(8) { }", "`RayDesc` means something to GLSL or to HLSL, so it cannot be a name here");
    // A name that is one of the words would be read as the word.
    const word = " is what `ray_begin` is told of how a ray is followed, so nothing may be called that";
    try expectRefused(withRay("uint ray_first_hit = 16u; " ++ start ++ ", ray_first_hit);"), "`ray_first_hit`" ++ word);
    try expectRefused("raytree world : 0;\nconst float ray_all_solid = 1.0;\ncompute(8) { }", "`ray_all_solid`" ++ word);
}

test "a ray is followed in the compute and the fragment stage, and nowhere else" {
    const follow = "ray_query ray; " ++ begin ++ "ray_next(ray); ";
    try expectRefused("raytree world : 0;\nvertex { " ++ follow ++ "position = vec4(0.0); }\nfragment { target = vec4(1.0); }", "`ray_begin` follows a ray, which the compute and the fragment stage can, and the vertex stage cannot");
    try expectRefused("raytree world : 0;\nfloat far() { " ++ follow ++ "return ray_distance(ray); }\nvertex { position = vec4(far()); }\nfragment { target = vec4(far()); }", "`far` follows a ray, which the compute and the fragment stage can, and the vertex stage, which cannot, calls it");
    try expectRefused("raytree world : 0;\nmesh(4) triangles(3, 1) { " ++ follow ++
        "set_mesh_outputs(3u, 1u); position[0] = vec4(0.0); indices[0] = uvec3(0u, 1u, 2u); }\nfragment { target = vec4(1.0); }", "and the mesh stage cannot");
}

test "a target with no rays says so" {
    for ([_]shader.target.Id{ .glsl_330, .glsl_es_300, .hlsl_50 }) |id| {
        const text = try testing.allocator.print("the {t} target cannot say a ray query; hlsl_66, dxil and spirv_vulkan can", .{id});
        defer testing.allocator.free(text);
        try expectRefusedBy(source("ray shadows"), .of(&.{id}), text);
    }
    try expectRefusedBy(source("rays"), .of(&.{.hlsl_50}), "the hlsl_50 target cannot say a ray query; hlsl_66, dxil and spirv_vulkan can");
    try expectRefusedBy(source("rays"), .of(&.{.glsl_330}), "the glsl_330 target cannot say a compute stage");
}

test "without a raytree the words of rays are names like any other" {
    var module = try compileModern(
        \\float ray_distance(float candidate_front) { return candidate_front * 2.0; }
        \\vertex { float raytree = 1.0; float ray_query = raytree; position = vec4(ray_query); }
        \\fragment { float ray_first_hit = 1.0; float ray_met = ray_distance(ray_first_hit); target = vec4(ray_met); }
    , .every);
    defer module.deinit();
    try testing.expectEqual(op.version_1_0, module.spirv_version);
    try expectContains(module.hlsl.fragment, "float ray_met = ray_distance(ray_first_hit);");
}
