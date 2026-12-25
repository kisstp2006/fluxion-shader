// SPDX-License-Identifier: MIT OR Apache-2.0

//! What the SPIR-V target has to be, held to.
//!
//! Three kinds of question, in the order they are cheapest to ask. **What the
//! words say**, which needs nothing: the header, lengths, ids and sections
//! (`spirv/check.zig`), and then the interface, the descriptors and the block
//! layout read back out of the decorations and held to what the shader said.
//! **What the target table does**, which is `compileWith` and `Module.output`
//! and a target row written outside the library. And **what other people's
//! readers make of it**: `spirv-val` under a Vulkan 1.0 environment,
//! `spirv-cross` turning it back into HLSL, and `dxc` compiling the HLSL the
//! library already wrote as shader model 6 - all through `toolchain.zig`, all
//! skipped, visibly, on a machine that has none of them.

const std = @import("std");
const testing = std.testing;

const shader = @import("root.zig");
const corpus = @import("corpus.zig");
const toolchain = @import("toolchain.zig");
const op = shader.spirv.op;
const check = shader.spirv.check;

const spirv_only: shader.Options = .{ .targets = .of(&.{.spirv_vulkan}) };

fn compileSpirv(source: []const u8, options: shader.Options) !shader.Module {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    return shader.compileWith(testing.allocator, source, &log.writer, options) catch |err| {
        std.debug.print("\n{s}\n", .{log.written()});
        return err;
    };
}

fn modern(name: []const u8) []const u8 {
    for (corpus.modern) |entry| {
        if (std.mem.eql(u8, entry.name, name)) return entry.source;
    }
    unreachable;
}

fn named(options: shader.Options) shader.Options {
    var with = options;
    with.debug_names = true;
    return with;
}

/// A module read for what it declares: names, decorations, and counts of what
/// it contains. Every question is a scan, which is fine at this size.
const Reader = struct {
    words: []const u32,

    fn instructions(self: Reader) check.Iterator {
        return .init(self.words);
    }

    /// The id `OpName` gave this name to.
    fn idOf(self: Reader, name: []const u8) ?u32 {
        var it = self.instructions();
        while (it.next() catch null) |instruction| {
            if (instruction.op != .name) continue;
            const bytes = std.mem.sliceAsBytes(instruction.words[2..]);
            const end = std.mem.findScalar(u8, bytes, 0) orelse continue;
            if (std.mem.eql(u8, bytes[0..end], name)) return instruction.words[1];
        }
        return null;
    }

    /// The literal after a decoration on an id, zero for one that has none, or
    /// null when the id does not carry it.
    fn decoration(self: Reader, id: u32, which: op.Decoration) ?u32 {
        var it = self.instructions();
        while (it.next() catch null) |instruction| {
            if (instruction.op != .decorate) continue;
            if (instruction.words[1] != id or instruction.words[2] != @backingInt(which)) continue;
            return if (instruction.words.len > 3) instruction.words[3] else 0;
        }
        return null;
    }

    fn storageClass(self: Reader, variable: u32) ?u32 {
        var it = self.instructions();
        while (it.next() catch null) |instruction| {
            if (instruction.op == .variable and instruction.words[2] == variable) return instruction.words[3];
        }
        return null;
    }

    fn count(self: Reader, opcode: op.Op) usize {
        var n: usize = 0;
        var it = self.instructions();
        while (it.next() catch null) |instruction| {
            if (instruction.op == opcode) n += 1;
        }
        return n;
    }
};

fn expectDecoration(r: Reader, name: []const u8, which: op.Decoration, value: u32) !void {
    const id = r.idOf(name) orelse {
        std.debug.print("\nno variable is named `{s}`\n", .{name});
        return error.TestUnexpectedResult;
    };
    const found = r.decoration(id, which) orelse {
        std.debug.print("\n`{s}` has no {t}\n", .{ name, which });
        return error.TestUnexpectedResult;
    };
    try testing.expectEqual(value, found);
}

// -------------------------------------------------------------------------
// What the words say
// -------------------------------------------------------------------------

test "every shader of the corpus is a well-formed module in both stages" {
    for (corpus.all) |entry| {
        var module = try compileSpirv(entry.source, spirv_only);
        defer module.deinit();
        const words = module.output(.spirv_vulkan).words;
        for ([_][]const u32{ words.vertex, words.fragment }) |stage| {
            var problems: std.Io.Writer.Allocating = .init(testing.allocator);
            defer problems.deinit();
            check.verify(testing.allocator, stage, &problems.writer) catch |err| {
                std.debug.print("\n`{s}`:\n{s}\n", .{ entry.name, problems.written() });
                return err;
            };
        }
    }
}

test "the header is SPIR-V 1.0, and the bound is one past the last id" {
    var module = try compileSpirv(corpus.sprites, spirv_only);
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;
    for ([_][]const u32{ words.vertex, words.fragment }) |stage| {
        try testing.expectEqual(op.magic, stage[0]);
        try testing.expectEqual(@as(u32, 0x00010000), stage[1]);
        try testing.expectEqual(@as(u32, 0), stage[4]);
        var highest: u32 = 0;
        var it: check.Iterator = .init(stage);
        while (try it.next()) |instruction| {
            const info = op.info(instruction.op);
            if (info.has_result) highest = @max(highest, instruction.words[if (info.has_type) 2 else 1]);
        }
        try testing.expectEqual(highest + 1, stage[3]);
    }
}

test "capability Shader, logical addressing, GLSL450, one entry point called main" {
    var module = try compileSpirv(corpus.sprites, spirv_only);
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;

    for ([_]struct { []const u32, u32 }{ .{ words.vertex, 0 }, .{ words.fragment, 4 } }) |stage| {
        const r: Reader = .{ .words = stage[0] };
        try testing.expectEqual(@as(usize, 1), r.count(.capability));
        try testing.expectEqual(@as(usize, 1), r.count(.memory_model));
        try testing.expectEqual(@as(usize, 1), r.count(.entry_point));
        try testing.expectEqual(@as(usize, 0), r.count(.extension));

        var it = r.instructions();
        while (try it.next()) |instruction| switch (instruction.op) {
            .capability => try testing.expectEqual(@as(u32, 1), instruction.words[1]),
            .memory_model => {
                try testing.expectEqual(@as(u32, 0), instruction.words[1]);
                try testing.expectEqual(@as(u32, 1), instruction.words[2]);
            },
            .entry_point => {
                // Vertex is model 0 and fragment is 4.
                try testing.expectEqual(stage[1], instruction.words[1]);
                const bytes = std.mem.sliceAsBytes(instruction.words[3..]);
                try testing.expect(std.mem.startsWith(u8, bytes, "main\x00"));
            },
            else => {},
        };
    }

    // The fragment stage has an origin, and the vertex stage has no mode.
    try testing.expectEqual(@as(usize, 0), (Reader{ .words = words.vertex }).count(.execution_mode));
    const fragment: Reader = .{ .words = words.fragment };
    try testing.expectEqual(@as(usize, 1), fragment.count(.execution_mode));
    var it = fragment.instructions();
    while (try it.next()) |instruction| {
        // OriginUpperLeft is execution mode 7.
        if (instruction.op == .execution_mode) try testing.expectEqual(@as(u32, 7), instruction.words[2]);
    }
}

test "attributes are inputs at their locations, varyings are matched by position" {
    var module = try compileSpirv(corpus.many_varyings, named(spirv_only));
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;
    const vertex: Reader = .{ .words = words.vertex };
    const fragment: Reader = .{ .words = words.fragment };
    const input = @backingInt(op.StorageClass.input);
    const output = @backingInt(op.StorageClass.output);

    // Attribute locations are the shader's own, holes and all.
    try expectDecoration(vertex, "a_pos", .location, 0);
    try expectDecoration(vertex, "a_col", .location, 3);
    try expectDecoration(vertex, "a_extra", .location, 5);
    try testing.expectEqual(input, vertex.storageClass(vertex.idOf("a_pos").?).?);
    // A fragment stage has no attributes at all.
    try testing.expectEqual(@as(?u32, null), fragment.idOf("a_pos"));

    // Varyings: declaration order, consecutive from zero, an output in the
    // vertex module and an input in the fragment module - every one of them,
    // although the fragment stage reads only two.
    const varyings = [_][]const u8{ "k_one", "k_two", "k_three", "k_four", "k_last" };
    for (varyings, 0..) |name, location| {
        try expectDecoration(vertex, name, .location, @intCast(location));
        try expectDecoration(fragment, name, .location, @intCast(location));
        try testing.expectEqual(output, vertex.storageClass(vertex.idOf(name).?).?);
        try testing.expectEqual(input, fragment.storageClass(fragment.idOf(name).?).?);
    }

    // `position` is an output that is the `Position` built-in; `target` is an
    // output at location 0.
    try expectDecoration(vertex, "fluxion_position", .built_in, @backingInt(op.BuiltIn.position));
    try testing.expectEqual(output, vertex.storageClass(vertex.idOf("fluxion_position").?).?);
    try expectDecoration(fragment, "fluxion_target", .location, 0);
    try testing.expectEqual(output, fragment.storageClass(fragment.idOf("fluxion_target").?).?);
}

test "a second colour is an output at location 1, and only where it is written" {
    var module = try compileSpirv(corpus.two_targets, named(spirv_only));
    defer module.deinit();
    const fragment: Reader = .{ .words = module.output(.spirv_vulkan).words.fragment };
    const output = @backingInt(op.StorageClass.output);
    try expectDecoration(fragment, "fluxion_target", .location, 0);
    try expectDecoration(fragment, "fluxion_target1", .location, 1);
    try testing.expectEqual(output, fragment.storageClass(fragment.idOf("fluxion_target1").?).?);

    var one = try compileSpirv(corpus.sprites, named(spirv_only));
    defer one.deinit();
    const single: Reader = .{ .words = one.output(.spirv_vulkan).words.fragment };
    try testing.expectEqual(@as(?u32, null), single.idOf("fluxion_target1"));
}

test "every colour written is an output at its own location, and the one left out is none" {
    var module = try compileSpirv(corpus.seven_targets, named(spirv_only));
    defer module.deinit();
    const fragment: Reader = .{ .words = module.output(.spirv_vulkan).words.fragment };
    for ([_]u32{ 1, 2, 4, 5, 6, 7 }) |n| {
        var name: [16]u8 = undefined;
        try expectDecoration(fragment, try std.fmt.bufPrint(&name, "fluxion_target{d}", .{n}), .location, n);
    }
    try testing.expectEqual(@as(?u32, null), fragment.idOf("fluxion_target3"));
}

test "an integer that crosses stages is flat, and a float is not" {
    var module = try compileSpirv(corpus.flat_varying, named(spirv_only));
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;
    for ([_][]const u32{ words.vertex, words.fragment }) |stage| {
        const r: Reader = .{ .words = stage };
        try testing.expect(r.decoration(r.idOf("which").?, .flat) != null);
        try testing.expect(r.decoration(r.idOf("shade").?, .flat) == null);
    }
}

test "vertex_index and instance_index are the built-ins, and only where they are read" {
    var module = try compileSpirv(corpus.index_builtins, named(spirv_only));
    defer module.deinit();
    const vertex: Reader = .{ .words = module.output(.spirv_vulkan).words.vertex };
    try expectDecoration(vertex, "fluxion_vertex_index", .built_in, @backingInt(op.BuiltIn.vertex_index));
    try expectDecoration(vertex, "fluxion_instance_index", .built_in, @backingInt(op.BuiltIn.instance_index));
    try testing.expectEqual(@as(u32, 42), vertex.decoration(vertex.idOf("fluxion_vertex_index").?, .built_in).?);
    try testing.expectEqual(@as(u32, 43), vertex.decoration(vertex.idOf("fluxion_instance_index").?, .built_in).?);

    // Only one of the two read: only one is declared, and it is an input the
    // entry point lists.
    var one = try compileSpirv(
        \\vertex { position = vec4(float(vertex_index)); }
        \\fragment { target = vec4(1.0); }
    , named(spirv_only));
    defer one.deinit();
    const only: Reader = .{ .words = one.output(.spirv_vulkan).words.vertex };
    try testing.expect(only.idOf("fluxion_vertex_index") != null);
    try testing.expectEqual(@as(?u32, null), only.idOf("fluxion_instance_index"));

    // Neither: no such variable at all.
    var none = try compileSpirv(corpus.sprites, named(spirv_only));
    defer none.deinit();
    const nothing: Reader = .{ .words = none.output(.spirv_vulkan).words.vertex };
    try testing.expectEqual(@as(?u32, null), nothing.idOf("fluxion_vertex_index"));
}

test "a block is a descriptor in set 0 at its slot, a texture is one in set 1" {
    var module = try compileSpirv(corpus.many_varyings, named(spirv_only));
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;

    // Every block and texture is in both modules, read or not: the vertex
    // stage does not sample either texture.
    for ([_][]const u32{ words.vertex, words.fragment }) |stage| {
        const r: Reader = .{ .words = stage };
        try expectDecoration(r, "fluxion_Frame", .descriptor_set, 0);
        try expectDecoration(r, "fluxion_Frame", .binding, 0);
        try expectDecoration(r, "fluxion_Tint", .descriptor_set, 0);
        try expectDecoration(r, "fluxion_Tint", .binding, 2);
        try expectDecoration(r, "first", .descriptor_set, 1);
        try expectDecoration(r, "first", .binding, 0);
        try expectDecoration(r, "second", .descriptor_set, 1);
        try expectDecoration(r, "second", .binding, 3);
        try testing.expectEqual(@backingInt(op.StorageClass.uniform), r.storageClass(r.idOf("fluxion_Tint").?).?);
        try testing.expectEqual(@backingInt(op.StorageClass.uniform_constant), r.storageClass(r.idOf("second").?).?);
        // A block is decorated `Block`, and it is the struct that is.
        try testing.expect(r.decoration(r.idOf("Tint").?, .block) != null);
    }
    try testing.expectEqual(shader.BindingLayout{}, module.binding);
}

test "the two set numbers are the layout's, and nothing else moves" {
    var module = try compileSpirv(corpus.many_varyings, named(.{
        .targets = .of(&.{.spirv_vulkan}),
        .binding = .{ .uniform_set = 3, .texture_set = 7 },
    }));
    defer module.deinit();
    const vertex: Reader = .{ .words = module.output(.spirv_vulkan).words.vertex };
    try expectDecoration(vertex, "fluxion_Tint", .descriptor_set, 3);
    try expectDecoration(vertex, "fluxion_Tint", .binding, 2);
    try expectDecoration(vertex, "second", .descriptor_set, 7);
    try expectDecoration(vertex, "second", .binding, 3);
    try testing.expectEqual(@as(u32, 3), module.binding.uniform_set);
}

test "buffers and images are the storage set, and the table set 3: samplers at 0, textures at 1" {
    var particles = try compileSpirv(modern("particles"), named(spirv_only));
    defer particles.deinit();
    const compute: Reader = .{ .words = particles.output(.spirv_vulkan).words.compute };
    // A readonly buffer is storage too, at its own slot.
    try expectDecoration(compute, "particles", .descriptor_set, 2);
    try expectDecoration(compute, "particles", .binding, 0);
    try expectDecoration(compute, "forces", .descriptor_set, 2);
    try expectDecoration(compute, "forces", .binding, 1);

    var images = try compileSpirv(modern("images"), named(spirv_only));
    defer images.deinit();
    const shading: Reader = .{ .words = images.output(.spirv_vulkan).words.compute };
    // Images come after the eight buffers.
    try expectDecoration(shading, "shaded", .descriptor_set, 2);
    try expectDecoration(shading, "shaded", .binding, 8);
    try expectDecoration(shading, "layers", .binding, 11);

    var tables = try compileSpirv(modern("bindless"), named(spirv_only));
    defer tables.deinit();
    const fragment: Reader = .{ .words = tables.output(.spirv_vulkan).words.fragment };
    try expectDecoration(fragment, "samplers", .descriptor_set, 3);
    try expectDecoration(fragment, "samplers", .binding, 0);
    try expectDecoration(fragment, "pictures", .descriptor_set, 3);
    try expectDecoration(fragment, "pictures", .binding, 1);
    try expectDecoration(fragment, "materials", .descriptor_set, 2);
    try expectDecoration(fragment, "materials", .binding, 0);
    // The texture and the sampler are combined where they are sampled.
    try testing.expectEqual(@as(usize, 1), fragment.count(.type_sampler));
    try testing.expectEqual(@as(usize, 1), fragment.count(.sampled_image));
}

/// What `SPV_KHR_ray_query` asks of a module, as no validator is always here:
/// the capability and the extension; a query that is a variable of a function,
/// handed over by its pointer and never loaded or stored; the raytree loaded
/// from a variable bound in the storage set and listed by the entry point; and
/// every operand and result of the type the instruction names.
fn checkRays(r: Reader) !void {
    var arena: std.heap.ArenaAllocator = .init(testing.allocator);
    defer arena.deinit();
    const a = arena.allocator();
    var made: std.AutoHashMapUnmanaged(u32, check.Instruction) = .empty;
    var it = r.instructions();
    while (try it.next()) |instruction| {
        const shape = op.info(instruction.op);
        if (shape.has_result) try made.put(a, instruction.words[if (shape.has_type) 2 else 1], instruction);
    }
    const Types = struct {
        made: std.AutoHashMapUnmanaged(u32, check.Instruction),

        fn is(self: @This(), ty: u32, wanted: shader.Type) !void {
            const w = self.made.get(ty).?.words;
            const opcode = self.made.get(ty).?.op;
            switch (wanted) {
                .bool => try testing.expectEqual(op.Op.type_bool, opcode),
                .uint => try testing.expectEqualSlices(u32, &.{ 32, 0 }, w[2..]),
                .float => {
                    try testing.expectEqual(op.Op.type_float, opcode);
                    try testing.expectEqual(@as(u32, 32), w[2]);
                },
                .vec2, .vec3 => {
                    try testing.expectEqual(op.Op.type_vector, opcode);
                    try testing.expectEqual(wanted.components(), w[3]);
                    try self.is(w[2], .float);
                },
                .raytree => try testing.expectEqual(op.Op.type_acceleration_structure, opcode),
                .ray_query => try testing.expectEqual(op.Op.type_ray_query, opcode),
                else => unreachable,
            }
        }

        fn valueIs(self: @This(), id: u32, wanted: shader.Type) !void {
            try self.is(self.made.get(id).?.words[1], wanted);
        }

        /// A variable of this storage class, of a type that is `wanted`.
        fn variableIs(self: @This(), id: u32, class: op.StorageClass, wanted: shader.Type) !void {
            const variable = self.made.get(id).?;
            try testing.expectEqual(op.Op.variable, variable.op);
            try testing.expectEqual(@backingInt(class), variable.words[3]);
            const pointer = self.made.get(variable.words[1]).?;
            try testing.expectEqual(@backingInt(class), pointer.words[2]);
            try self.is(pointer.words[3], wanted);
        }

        fn constant(self: @This(), id: u32) !u32 {
            const instruction = self.made.get(id).?;
            try testing.expectEqual(op.Op.constant, instruction.op);
            try self.is(instruction.words[1], .uint);
            return instruction.words[3];
        }
    };
    const types: Types = .{ .made = made };

    var capability = false;
    var extension = false;
    var listed: []const u32 = &.{};
    it = r.instructions();
    while (try it.next()) |instruction| {
        const w = instruction.words;
        switch (instruction.op) {
            .capability => capability = capability or w[1] == @backingInt(op.Capability.ray_query),
            .extension => extension = extension or std.mem.startsWith(u8, std.mem.sliceAsBytes(w[1..]), "SPV_KHR_ray_query\x00"),
            .entry_point => listed = w[3..],
            .ray_query_initialize => {
                try types.variableIs(w[1], .function, .ray_query);
                try types.valueIs(w[2], .raytree);
                const world = made.get(w[2]).?;
                try testing.expectEqual(op.Op.load, world.op);
                try types.variableIs(world.words[3], .uniform_constant, .raytree);
                try testing.expectEqual(@as(?u32, 2), r.decoration(world.words[3], .descriptor_set));
                try testing.expectEqual(@as(?u32, 12), r.decoration(world.words[3], .binding));
                try testing.expect(std.mem.findScalar(u32, listed, world.words[3]) != null);
                _ = try types.constant(w[3]);
                for (w[4..], [_]shader.Type{ .uint, .vec3, .float, .vec3, .float }) |id, ty| try types.valueIs(id, ty);
            },
            .ray_query_confirm_intersection => try types.variableIs(w[1], .function, .ray_query),
            .ray_query_proceed => {
                try types.is(w[1], .bool);
                try types.variableIs(w[3], .function, .ray_query);
            },
            .ray_query_get_intersection_type, .ray_query_get_intersection_t, .ray_query_get_intersection_instance_custom_index, .ray_query_get_intersection_geometry_index, .ray_query_get_intersection_primitive_index, .ray_query_get_intersection_barycentrics, .ray_query_get_intersection_front_face => {
                try types.is(w[1], switch (instruction.op) {
                    .ray_query_get_intersection_t => .float,
                    .ray_query_get_intersection_barycentrics => .vec2,
                    .ray_query_get_intersection_front_face => .bool,
                    else => .uint,
                });
                try types.variableIs(w[3], .function, .ray_query);
                // The candidate, or the hit that was kept.
                try testing.expect(try types.constant(w[4]) <= 1);
            },
            .load, .store => {
                const variable = made.get(if (instruction.op == .load) w[3] else w[1]).?;
                if (variable.op != .variable) continue;
                const held = made.get(made.get(variable.words[1]).?.words[3]).?;
                try testing.expect(held.op != .type_ray_query);
            },
            else => {},
        }
    }
    try testing.expect(capability and extension);
}

test "a ray is a ray query of its function, and its raytree the storage set's binding 12" {
    var rays = try compileSpirv(modern("rays"), named(spirv_only));
    defer rays.deinit();
    const compute: Reader = .{ .words = rays.output(.spirv_vulkan).words.compute };
    try checkRays(compute);
    try expectDecoration(compute, "world", .descriptor_set, 2);
    try expectDecoration(compute, "world", .binding, 12);
    // Beside the buffer and the image it shares the set with.
    try expectDecoration(compute, "surfaces", .binding, 0);
    try expectDecoration(compute, "lit", .binding, 8);
    try testing.expectEqual(@as(usize, 1), compute.count(.ray_query_initialize));
    try testing.expectEqual(@as(usize, 1), compute.count(.ray_query_proceed));
    try testing.expectEqual(@as(usize, 1), compute.count(.ray_query_confirm_intersection));
    try testing.expectEqual(@as(usize, 1), compute.count(.ray_query_get_intersection_type));
    // Each is read once of the candidate and once of the hit.
    for ([_]op.Op{ .ray_query_get_intersection_t, .ray_query_get_intersection_instance_custom_index, .ray_query_get_intersection_geometry_index, .ray_query_get_intersection_primitive_index, .ray_query_get_intersection_barycentrics, .ray_query_get_intersection_front_face }) |reader| {
        try testing.expectEqual(@as(usize, 2), compute.count(reader));
    }

    var shadows = try compileSpirv(modern("ray shadows"), named(spirv_only));
    defer shadows.deinit();
    const words = shadows.output(.spirv_vulkan).words;
    const fragment: Reader = .{ .words = words.fragment };
    try checkRays(fragment);
    try testing.expectEqual(@as(usize, 2), fragment.count(.ray_query_initialize));
    // The first hit of a world all solid, its back passed through; and every
    // triangle a candidate, its front passed through.
    var flags: [2]u32 = undefined;
    var found: usize = 0;
    var it = fragment.instructions();
    while (try it.next()) |instruction| {
        if (instruction.op != .ray_query_initialize) continue;
        flags[found] = constantValue(fragment, instruction.words[3]).?;
        found += 1;
    }
    try testing.expectEqualSlices(u32, &.{ 0x15, 0x22 }, &flags);
    // The vertex stage follows no ray, and asks for none.
    const vertex: Reader = .{ .words = words.vertex };
    try testing.expectEqual(@as(usize, 1), vertex.count(.capability));
    try testing.expectEqual(@as(usize, 0), vertex.count(.extension));
    try testing.expectEqual(@as(usize, 0), vertex.count(.type_acceleration_structure));

    // The raytree goes where the storage set does.
    var moved = try compileSpirv(modern("rays"), .{ .targets = .of(&.{.spirv_vulkan}), .debug_names = true, .binding = .{ .storage_set = 5 } });
    defer moved.deinit();
    try expectDecoration(.{ .words = moved.output(.spirv_vulkan).words.compute }, "world", .descriptor_set, 5);
}

/// What an `OpConstant` holds, or null when `id` is none.
fn constantValue(r: Reader, id: u32) ?u32 {
    var it = r.instructions();
    while (it.next() catch null) |instruction| {
        if (instruction.op == .constant and instruction.words[2] == id) return instruction.words[3];
    }
    return null;
}

/// The literal after a member's decoration, or null when it has none.
fn memberDecoration(r: Reader, structure: u32, member: u32, which: op.Decoration) ?u32 {
    var it = r.instructions();
    while (it.next() catch null) |instruction| {
        if (instruction.op != .member_decorate or instruction.words[1] != structure or instruction.words[2] != member) continue;
        if (instruction.words[3] != @backingInt(which)) continue;
        return if (instruction.words.len > 4) instruction.words[4] else 0;
    }
    return null;
}

/// The type instruction that makes `id`.
fn definition(r: Reader, id: u32) ?check.Instruction {
    var it = r.instructions();
    while (it.next() catch null) |instruction| {
        const shape = op.info(instruction.op);
        if (shape.has_result and !shape.has_type and instruction.words.len > 1 and instruction.words[1] == id) return instruction;
    }
    return null;
}

test "a buffer's bools are words, and its matrices' columns lie at std430's stride" {
    var module = try compileSpirv(modern("joints"), named(spirv_only));
    defer module.deinit();
    const compute: Reader = .{ .words = module.output(.spirv_vulkan).words.compute };
    const joint = compute.idOf("Joint").?;
    // turn: a mat3 at 0, its columns 16 apart; visible: a word at 48; squash:
    // a mat2 at 56, its columns 8 apart; weight at 72; 80 bytes in all.
    for ([_]u32{ 0, 48, 56, 72 }, 0..) |offset, member| try testing.expectEqual(@as(?u32, offset), memberDecoration(compute, joint, @intCast(member), .offset));
    try testing.expectEqual(@as(?u32, 16), memberDecoration(compute, joint, 0, .matrix_stride));
    try testing.expectEqual(@as(?u32, 8), memberDecoration(compute, joint, 2, .matrix_stride));
    try testing.expectEqual(@as(?u32, 0), memberDecoration(compute, joint, 2, .col_major));
    // The bool is kept as a 32-bit uint, which SPIR-V gives a size.
    const fields = definition(compute, joint).?;
    const visible = definition(compute, fields.words[2 + 1]).?;
    try testing.expectEqual(op.Op.type_int, visible.op);
    try testing.expectEqual(@as(u32, 32), visible.words[2]);
    try testing.expectEqual(@as(u32, 0), visible.words[3]);
    // Each buffer's elements: 80, a mat2's 16, a mat3's 48, a bool's 4.
    var strides: std.ArrayList(u32) = .empty;
    defer strides.deinit(testing.allocator);
    var it = compute.instructions();
    while (it.next() catch null) |instruction| {
        if (instruction.op == .decorate and instruction.words[2] == @backingInt(op.Decoration.array_stride)) try strides.append(testing.allocator, instruction.words[3]);
    }
    for ([_]u32{ 80, 16, 48, 4 }) |stride| try testing.expect(std.mem.findScalar(u32, strides.items, stride) != null);
    // A read turns the word back into a bool, and a write makes one of it.
    try testing.expect(compute.count(.i_not_equal) >= 3);
    try testing.expect(compute.count(.select) >= 1);
}

test "every field of every block has the offset the checker computed" {
    for (corpus.all) |entry| {
        var module = try compileSpirv(entry.source, spirv_only);
        defer module.deinit();
        const words = module.output(.spirv_vulkan).words;

        for ([_][]const u32{ words.vertex, words.fragment }) |stage| {
            var arena: std.heap.ArenaAllocator = .init(testing.allocator);
            defer arena.deinit();
            const layouts = try check.uniformBlocks(arena.allocator(), stage);
            try testing.expectEqual(module.blocks.len, layouts.len);

            for (module.blocks) |block| {
                // The layout of the block that sits at this binding.
                const layout = for (layouts) |candidate| {
                    if (candidate.binding == block.slot) break candidate;
                } else {
                    std.debug.print("\n`{s}`: no block at binding {d}\n", .{ entry.name, block.slot });
                    return error.TestUnexpectedResult;
                };
                try testing.expectEqual(@as(u32, 0), layout.set);
                try testing.expectEqual(block.fields.len, layout.members.len);
                for (block.fields, layout.members) |field, member| {
                    if (field.offset != member.offset) {
                        std.debug.print("\n`{s}`: `{s}.{s}` is at {d} in the module and {d} in Module.Block\n", .{
                            entry.name, block.name, field.name, member.offset, field.offset,
                        });
                        return error.TestUnexpectedResult;
                    }
                    // A matrix is column-major with a register per column;
                    // nothing else carries either.
                    try testing.expectEqual(field.ty.isMatrix(), member.col_major);
                    try testing.expectEqual(@as(?u32, if (field.ty.isMatrix()) 16 else null), member.matrix_stride);
                    // And the field fits in the block that holds it.
                    try testing.expect(field.offset + field.ty.sizeInBlock() <= block.size);
                }
            }
        }
    }
}

test "a mat3 and a mat2 in a block start a register and take a register per column" {
    var module = try compileSpirv(corpus.matrix_block, spirv_only);
    defer module.deinit();
    const frame = module.block("Frame").?;
    // A float, then a mat3 that starts a register, a float packed after it,
    // a mat2 that starts one, a vec3 and the float that goes in its fourth
    // word, a vec2, a mat4, an int.
    try testing.expectEqual(@as(?u32, 0), frame.offsetOf("lead"));
    try testing.expectEqual(@as(?u32, 16), frame.offsetOf("m3"));
    try testing.expectEqual(@as(?u32, 64), frame.offsetOf("between"));
    try testing.expectEqual(@as(?u32, 80), frame.offsetOf("m2"));
    try testing.expectEqual(@as(?u32, 112), frame.offsetOf("v"));
    try testing.expectEqual(@as(?u32, 124), frame.offsetOf("pinch"));
    try testing.expectEqual(@as(?u32, 128), frame.offsetOf("w"));
    try testing.expectEqual(@as(?u32, 144), frame.offsetOf("m4"));
    try testing.expectEqual(@as(?u32, 208), frame.offsetOf("count"));
    try testing.expectEqual(@as(u32, 224), frame.size);
}

test "a type or a constant is written once" {
    for (corpus.all) |entry| {
        var module = try compileSpirv(entry.source, spirv_only);
        defer module.deinit();
        const words = module.output(.spirv_vulkan).words;
        for ([_][]const u32{ words.vertex, words.fragment }) |stage| {
            var arena: std.heap.ArenaAllocator = .init(testing.allocator);
            defer arena.deinit();
            var seen: std.StringHashMapUnmanaged(void) = .empty;

            var it: check.Iterator = .init(stage);
            while (try it.next()) |instruction| {
                if (op.section(instruction.op) != .types) continue;
                // A struct is one type per block and a variable is one variable, and
                // neither is the same as another; everything else is its opcode and operands.
                if (instruction.op == .type_struct or instruction.op == .variable) continue;
                const info = op.info(instruction.op);
                var key: std.ArrayList(u32) = .empty;
                try key.append(arena.allocator(), @backingInt(instruction.op));
                // Leave out the result id, which is what differs.
                const result_at: usize = if (info.has_type) 2 else 1;
                for (instruction.words[1..], 1..) |word, at| {
                    if (at != result_at) try key.append(arena.allocator(), word);
                }
                const gop = try seen.getOrPut(arena.allocator(), std.mem.sliceAsBytes(key.items));
                if (gop.found_existing) {
                    std.debug.print("\n`{s}`: {t} is written twice\n", .{ entry.name, instruction.op });
                    return error.TestUnexpectedResult;
                }
            }
        }
    }
}

test "the extended set is imported only when a builtin uses it" {
    var plain = try compileSpirv(corpus.sprites, spirv_only);
    defer plain.deinit();
    try testing.expectEqual(@as(usize, 0), (Reader{ .words = plain.output(.spirv_vulkan).words.fragment }).count(.ext_inst_import));

    var busy = try compileSpirv(corpus.quad, spirv_only);
    defer busy.deinit();
    const vertex: Reader = .{ .words = busy.output(.spirv_vulkan).words.vertex };
    try testing.expectEqual(@as(usize, 1), vertex.count(.ext_inst_import));
    try testing.expect(vertex.count(.ext_inst) >= 1);
}

test "names are there when asked for and not otherwise" {
    var quiet = try compileSpirv(corpus.kitchen_sink, spirv_only);
    defer quiet.deinit();
    const q: Reader = .{ .words = quiet.output(.spirv_vulkan).words.vertex };
    try testing.expectEqual(@as(usize, 0), q.count(.name));
    try testing.expectEqual(@as(usize, 0), q.count(.member_name));

    var loud = try compileSpirv(corpus.kitchen_sink, named(spirv_only));
    defer loud.deinit();
    const l: Reader = .{ .words = loud.output(.spirv_vulkan).words.vertex };
    try testing.expect(l.count(.name) > 10);
    try testing.expect(l.count(.member_name) >= 8);
    try testing.expect(l.idOf("spin") != null);
    try testing.expect(l.idOf("main") != null);
}

test "the same shader is the same words, every time" {
    for (corpus.all) |entry| {
        var one = try compileSpirv(entry.source, spirv_only);
        defer one.deinit();
        var two = try compileSpirv(entry.source, spirv_only);
        defer two.deinit();
        const a = one.output(.spirv_vulkan).words;
        const b = two.output(.spirv_vulkan).words;
        try testing.expectEqualSlices(u32, a.vertex, b.vertex);
        try testing.expectEqualSlices(u32, a.fragment, b.fragment);
    }
}

test "the words are handed over as four-aligned bytes" {
    var module = try compileSpirv(corpus.quad, spirv_only);
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;
    try testing.expectEqual(words.vertex.len * 4, words.vertexBytes().len);
    try testing.expectEqual(@as(usize, 0), @intFromPtr(words.vertexBytes().ptr) % 4);
    try testing.expectEqual(@as(usize, 0), @intFromPtr(words.fragmentBytes().ptr) % 4);
    try testing.expectEqual(@as(u8, 0x03), words.vertexBytes()[0]);
    try testing.expectEqual(@as(u8, 0x02), words.vertexBytes()[1]);
    try testing.expectEqual(@as(u8, 0x23), words.vertexBytes()[2]);
    try testing.expectEqual(@as(u8, 0x07), words.vertexBytes()[3]);
}

// -------------------------------------------------------------------------
// What the lowering does
// -------------------------------------------------------------------------

test "discard is OpKill and a loop is a loop merge" {
    var module = try compileSpirv(corpus.loops_and_discard, spirv_only);
    defer module.deinit();
    const fragment: Reader = .{ .words = module.output(.spirv_vulkan).words.fragment };
    try testing.expect(fragment.count(.kill) >= 5);
    // march: a for and a while; the stage: for, for, while, for.
    try testing.expectEqual(@as(usize, 6), fragment.count(.loop_merge));
    try testing.expect(fragment.count(.selection_merge) >= 8);
    // The vertex stage has neither, and does not have the functions either.
    const vertex: Reader = .{ .words = module.output(.spirv_vulkan).words.vertex };
    try testing.expectEqual(@as(usize, 0), vertex.count(.kill));
    try testing.expectEqual(@as(usize, 0), vertex.count(.loop_merge));
    try testing.expectEqual(@as(usize, 1), vertex.count(.function));
    try testing.expectEqual(@as(usize, 4), fragment.count(.function));
}

test "a loop's [[unroll]] and [[dont_unroll]] are its loop merge's loop control" {
    var module = try compileSpirv(
        \\vertex { position = vec4(0.0, 0.0, 0.0, 1.0); }
        \\fragment {
        \\    float total = 0.0;
        \\    [[dont_unroll]] for (int i = 0; i < 8; i += 1) { total = total + 1.0; }
        \\    [[unroll]] while (total < 12.0) { total = total + 1.0; }
        \\    for (int k = 0; k < 2; k += 1) { total = total + 1.0; }
        \\    target = vec4(total);
        \\}
    , spirv_only);
    defer module.deinit();
    const fragment: Reader = .{ .words = module.output(.spirv_vulkan).words.fragment };
    // In the order they are written: DontUnroll, Unroll, None.
    var controls: [3]u32 = undefined;
    var found: usize = 0;
    var it = fragment.instructions();
    while (try it.next()) |instruction| {
        if (instruction.op != .loop_merge) continue;
        controls[found] = instruction.words[3];
        found += 1;
    }
    try testing.expectEqual(@as(usize, 3), found);
    try testing.expectEqualSlices(u32, &.{ 0x2, 0x1, 0x0 }, &controls);
}

test "sample is an implicit level in a fragment and level zero in a vertex" {
    var module = try compileSpirv(corpus.vertex_texture, spirv_only);
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;
    const vertex: Reader = .{ .words = words.vertex };
    try testing.expectEqual(@as(usize, 1), vertex.count(.image_sample_explicit_lod));
    try testing.expectEqual(@as(usize, 0), vertex.count(.image_sample_implicit_lod));

    var sprites = try compileSpirv(corpus.sprites, spirv_only);
    defer sprites.deinit();
    const fragment: Reader = .{ .words = sprites.output(.spirv_vulkan).words.fragment };
    try testing.expectEqual(@as(usize, 1), fragment.count(.image_sample_implicit_lod));
    try testing.expectEqual(@as(usize, 0), fragment.count(.image_sample_explicit_lod));
}

test "a function is written into a stage only if the stage reaches it" {
    var module = try compileSpirv(corpus.derivative_in_a_function, spirv_only);
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;
    // The vertex module is `main` alone, so its derivatives-free; the
    // fragment module has `slope` and `main`, and `OpDPdx` once.
    try testing.expectEqual(@as(usize, 1), (Reader{ .words = words.vertex }).count(.function));
    try testing.expectEqual(@as(usize, 0), (Reader{ .words = words.vertex }).count(.dpdx));
    try testing.expectEqual(@as(usize, 2), (Reader{ .words = words.fragment }).count(.function));
    try testing.expectEqual(@as(usize, 1), (Reader{ .words = words.fragment }).count(.dpdx));
    try testing.expectEqual(@as(usize, 1), (Reader{ .words = words.fragment }).count(.dpdy));
}

test "a whole number meets a float as a constant when it can and a conversion when it must" {
    var literal = try compileSpirv(
        \\vertex { float t = 3.0; t = t * 2; t += 1; position = vec4(t * 4); }
        \\fragment { target = vec4(1.0); }
    , spirv_only);
    defer literal.deinit();
    // Three whole numbers written where a float is wanted, and not one
    // conversion: they are float constants.
    try testing.expectEqual(@as(usize, 0), (Reader{ .words = literal.output(.spirv_vulkan).words.vertex }).count(.convert_s_to_f));

    var variable = try compileSpirv(
        \\attribute int lane : 0;
        \\vertex { float t = 3.0; t = t * lane; position = vec4(t); }
        \\fragment { target = vec4(1.0); }
    , spirv_only);
    defer variable.deinit();
    try testing.expectEqual(@as(usize, 1), (Reader{ .words = variable.output(.spirv_vulkan).words.vertex }).count(.convert_s_to_f));
}

test "a constant made of constants is one constant" {
    var module = try compileSpirv(
        \\vertex { position = vec4(1.0, 0.0, 0.0, 1.0) + vec4(-1.0); }
        \\fragment { target = vec4(0.5); }
    , spirv_only);
    defer module.deinit();
    const vertex: Reader = .{ .words = module.output(.spirv_vulkan).words.vertex };
    // Two composite constants, and no construction at run time at all.
    try testing.expectEqual(@as(usize, 2), vertex.count(.constant_composite));
    try testing.expectEqual(@as(usize, 0), vertex.count(.composite_construct));
}

// -------------------------------------------------------------------------
// What it will not do, and says so
// -------------------------------------------------------------------------

fn expectUnsupported(source: []const u8, wanted: []const u8) !void {
    // The text targets are fine with it: only SPIR-V objects - and so does
    // `compile`, which writes SPIR-V too.
    var text = try compileSpirv(source, .{ .targets = .text_targets });
    text.deinit();

    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    const result = shader.compileWith(testing.allocator, source, &log.writer, spirv_only);
    try testing.expectError(shader.Error.CompileFailed, result);
    if (std.mem.find(u8, log.written(), wanted) == null) {
        std.debug.print("\nexpected `{s}` in:\n{s}\n", .{ wanted, log.written() });
        return error.TestUnexpectedResult;
    }
    try testing.expect(std.mem.find(u8, log.written(), "spirv_vulkan") != null);
}

test "recursion is refused, by name, rather than written" {
    try expectUnsupported(
        \\float loop_forever(float x) { return loop_forever(x); }
        \\vertex { position = vec4(loop_forever(1.0)); }
        \\fragment { target = vec4(1.0); }
    , "no recursion");
    try expectUnsupported(
        \\float ping(float x) { return pong(x); }
        \\float pong(float x) { return ping(x); }
        \\vertex { position = vec4(1.0); }
        \\fragment { target = vec4(ping(1.0)); }
    , "no recursion");
}

test "a derivative in the vertex stage is refused" {
    try expectUnsupported(
        \\varying float v;
        \\vertex { v = 1.0; position = vec4(ddx(v)); }
        \\fragment { target = vec4(v); }
    , "derivative");
}

test "a function that takes a texture is refused: a sampled image is not a value SPIR-V passes" {
    try expectUnsupported(
        \\texture2d atlas : 0;
        \\float first(texture2d t) { return sample(t, vec2(0.0)).x; }
        \\vertex { position = vec4(1.0); }
        \\fragment { target = vec4(first(atlas)); }
    , "texture");
}

test "a constant that refers to itself is refused rather than looped on" {
    try expectUnsupported(
        \\const float a = b;
        \\const float b = a;
        \\vertex { position = vec4(a); }
        \\fragment { target = vec4(1.0); }
    , "refers to itself");
}

// -------------------------------------------------------------------------
// The two rules the checker gained because SPIR-V could not lower without them
// -------------------------------------------------------------------------

fn expectRefused(source: []const u8, wanted: []const u8) !void {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    const result = shader.compile(testing.allocator, source, &log.writer);
    try testing.expectError(shader.Error.CompileFailed, result);
    if (std.mem.find(u8, log.written(), wanted) == null) {
        std.debug.print("\nexpected `{s}` in:\n{s}\n", .{ wanted, log.written() });
        return error.TestUnexpectedResult;
    }
}

test "a whole number and a float make a float, whichever is on the left" {
    var module = try compileSpirv(
        \\attribute int lane : 0;
        \\vertex { float a = lane + 0.5; float b = 0.5 + lane; float c = lane * 2.0; position = vec4(a, b, c, 1.0); }
        \\fragment { target = vec4(1.0); }
    , .{});
    module.deinit();
    // `lane * 0.5` used to be typed as an int - the left operand's type - so
    // this was accepted, and a driver said no later. It is a float, which does
    // not go in an int.
    try expectRefused(
        \\attribute int lane : 0;
        \\vertex { int a = lane * 0.5; position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , "a int was wanted");
}

test "two bools are compared for equality and not for order" {
    try expectRefused(
        \\vertex { position = vec4(1.0); bool a = true < false; }
        \\fragment { target = vec4(1.0); }
    , "orders numbers");
    var equal = try compileSpirv(
        \\vertex { bool a = true == false; bool b = a != true; position = vec4(1.0); }
        \\fragment { target = vec4(1.0); }
    , spirv_only);
    equal.deinit();
}

// -------------------------------------------------------------------------
// The table of targets
// -------------------------------------------------------------------------

test "compile writes every target, SPIR-V too, and asking for SPIR-V alone writes only that" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();

    var text = try shader.compile(testing.allocator, corpus.sprites, &log.writer);
    defer text.deinit();
    try testing.expect(text.glsl.vertex.len > 0);
    try testing.expect(text.hlsl.fragment.len > 0);
    try testing.expect(text.spirv.vertex.len > 5);
    // The fields are four of the table's rows.
    try testing.expectEqualStrings(text.glsl.vertex, text.output(.glsl_330).text.vertex);
    try testing.expectEqualStrings(text.glsl_es.fragment, text.output(.glsl_es_300).text.fragment);
    try testing.expectEqualStrings(text.hlsl.vertex, text.output(.hlsl_50).text.vertex);
    try testing.expectEqualSlices(u32, text.spirv.fragment, text.output(.spirv_vulkan).words.fragment);

    // Only the text ones, when that is what is asked for.
    var only_text = try shader.compileWith(testing.allocator, corpus.sprites, &log.writer, .{ .targets = .text_targets });
    defer only_text.deinit();
    try testing.expectEqual(std.meta.Tag(shader.Output).none, std.meta.activeTag(only_text.output(.spirv_vulkan)));
    try testing.expectEqual(@as(usize, 0), only_text.spirv.vertex.len);

    var binary = try shader.compileWith(testing.allocator, corpus.sprites, &log.writer, spirv_only);
    defer binary.deinit();
    try testing.expectEqual(@as(usize, 0), binary.glsl.vertex.len);
    try testing.expectEqual(@as(usize, 0), binary.hlsl.fragment.len);
    try testing.expect(binary.output(.spirv_vulkan).words.vertex.len > 5);
    try testing.expectEqual(std.meta.Tag(shader.Output).none, std.meta.activeTag(binary.output(.glsl_330)));
    // The reflection is the same whichever targets ran.
    try testing.expectEqual(text.attributes.len, binary.attributes.len);
    try testing.expectEqual(text.blocks[0].size, binary.blocks[0].size);
}

test "asking for everything gives everything, and the words are the words asked for alone" {
    var log: std.Io.Writer.Allocating = .init(testing.allocator);
    defer log.deinit();
    var all = try shader.compileWith(testing.allocator, corpus.quad, &log.writer, .{
        .targets = .of(&.{ .glsl_330, .glsl_es_300, .hlsl_50, .spirv_vulkan }),
    });
    defer all.deinit();
    var alone = try shader.compileWith(testing.allocator, corpus.quad, &log.writer, spirv_only);
    defer alone.deinit();
    try testing.expect(all.glsl.vertex.len > 0);
    try testing.expectEqualSlices(u32, alone.output(.spirv_vulkan).words.fragment, all.output(.spirv_vulkan).words.fragment);
}
// -------------------------------------------------------------------------
// The validators
// -------------------------------------------------------------------------

test "spirv-val accepts every shader of the corpus, both stages, as Vulkan 1.0" {
    if (toolchain.find(.spirv_val) == null) {
        std.debug.print("\nspirv-val is not installed: skipping\n", .{});
        return error.SkipZigTest;
    }
    for (corpus.all) |entry| {
        try toolchain.checkShader(testing.allocator, entry.name, entry.source, entry.hlsl_valid, .{
            .spirv_cross = false,
            .dxc = false,
        });
    }
}

test "spirv-cross reads every module back as HLSL" {
    if (toolchain.find(.spirv_cross) == null) {
        std.debug.print("\nspirv-cross is not installed: skipping\n", .{});
        return error.SkipZigTest;
    }
    for (corpus.all) |entry| {
        try toolchain.checkShader(testing.allocator, entry.name, entry.source, entry.hlsl_valid, .{
            .spirv_val = false,
            .dxc = false,
        });
    }
}

test "every stage of the modern corpus is SPIR-V 1.5, HLSL 6.6 and DXIL the tools take" {
    if (toolchain.find(.dxc) == null) std.debug.print("\ndxc is not installed: the modern corpus's HLSL is not compiled\n", .{});
    if (toolchain.dxcDirectory() == null) std.debug.print("\nDXC was not fetched: the modern corpus has no DXIL\n", .{});
    for (corpus.modern) |entry| try toolchain.checkModern(testing.allocator, entry.name, entry.source, entry.hlsl_50);
}

test "dxc compiles the HLSL the library already wrote, as shader model 6.0 and 5.1" {
    if (toolchain.find(.dxc) == null) {
        std.debug.print("\ndxc is not installed: skipping\n", .{});
        return error.SkipZigTest;
    }
    for (corpus.all) |entry| {
        try toolchain.checkShader(testing.allocator, entry.name, entry.source, entry.hlsl_valid, .{
            .spirv_val = false,
            .spirv_cross = false,
        });
    }
}

// -------------------------------------------------------------------------
// std140 and the Direct3D constant buffer
// -------------------------------------------------------------------------

/// One block that has nothing in it Direct3D packs differently from
/// `std140`, and six that each have one thing: a scalar and then a `vec2` or a
/// `vec3`, or a `mat2` or a `mat3` and then something that fits in the space
/// its last column leaves.
const constant_buffers =
    \\uniform Safe : 0 {
    \\    vec3 b; float c; vec2 d; vec4 e; mat4 f; float g;
    \\    mat3 h; vec3 i; mat2 j; vec4 k; mat3 l; vec2 m; mat2 n; mat4 o; int p;
    \\}
    \\uniform Lone2 : 1 { float a2; vec2 v2; }
    \\uniform Lone3 : 2 { float a3; vec3 v3; }
    \\uniform A : 3 { mat2 r; float s; vec2 t; }
    \\uniform B : 4 { mat3 u; vec2 v; float w; }
    \\uniform C : 5 { mat3 x; float y; vec3 z; }
    \\uniform D : 6 { mat2 aa; vec2 bb; vec3 cc; }
    \\
    \\vertex { position = vec4(1.0); }
    \\
    \\fragment {
    \\    float s0 = b.x + c + d.x + e.x + (f * vec4(1.0)).x + g + (h * vec3(1.0)).x + i.x
    \\        + (j * vec2(1.0)).x + k.x + (l * vec3(1.0)).x + m.x + (n * vec2(1.0)).x
    \\        + (o * vec4(1.0)).x + float(p);
    \\    float s1 = a2 + v2.x + a3 + v3.x;
    \\    float s2 = (r * vec2(1.0)).x + s + t.x + (u * vec3(1.0)).x + v.x + w
    \\        + (x * vec3(1.0)).x + y + z.x + (aa * vec2(1.0)).x + bb.x + cc.x;
    \\    target = vec4(s0, s1, s2, 1.0);
    \\}
;

/// The byte offset `dxc` says a constant buffer's member is at, out of its
/// disassembly listing.
fn d3dOffset(listing: []const u8, block: []const u8, field: []const u8) ?u32 {
    var inside = false;
    var lines = std.mem.splitScalar(u8, listing, '\n');
    while (lines.next()) |raw| {
        const line = std.mem.trim(u8, raw, " \t\r;");
        if (std.mem.startsWith(u8, line, "cbuffer ")) {
            inside = std.mem.eql(u8, std.mem.trim(u8, line["cbuffer ".len..], " "), block);
            continue;
        }
        if (!inside) continue;
        // A member: `column_major float3x3 u;   ; Offset:    0`.
        const offset_at = std.mem.find(u8, raw, "; Offset:") orelse continue;
        const declaration = std.mem.trim(u8, raw[std.mem.findScalar(u8, raw, ';').? + 1 .. offset_at], " \t;");
        if (std.mem.startsWith(u8, declaration, "}")) return null;
        var words = std.mem.tokenizeAny(u8, declaration, " \t;");
        var last: []const u8 = "";
        while (words.next()) |word| last = word;
        if (!std.mem.eql(u8, last, field)) continue;
        const digits = std.mem.trim(u8, raw[offset_at + "; Offset:".len ..], " \t\r");
        const end = std.mem.findAny(u8, digits, " \t") orelse digits.len;
        return std.fmt.parseInt(u32, digits[0..end], 10) catch null;
    }
    return null;
}

test "the Direct3D constant buffer uses the std140 offsets in the reflection" {
    if (toolchain.find(.dxc) == null) {
        std.debug.print("\ndxc is not installed: skipping\n", .{});
        return error.SkipZigTest;
    }
    var module = try compileSpirv(constant_buffers, .{});
    defer module.deinit();
    const listing = try toolchain.dxcListing(testing.allocator, module.hlsl.fragment, "ps_6_0");
    defer testing.allocator.free(listing);

    for (module.blocks) |block| {
        for (block.fields) |field| {
            const there = d3dOffset(listing, block.name, field.name) orelse {
                std.debug.print("\ndxc did not list `{s}.{s}`:\n{s}\n", .{ block.name, field.name, listing });
                return error.TestUnexpectedResult;
            };
            if (there != field.offset) {
                std.debug.print("\n`{s}.{s}`: Direct3D puts it at {d}, but reflection says {d}\n", .{
                    block.name, field.name, there, field.offset,
                });
                return error.TestUnexpectedResult;
            }
        }
    }
}
