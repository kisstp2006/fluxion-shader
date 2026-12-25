// SPDX-License-Identifier: MIT OR Apache-2.0

//! The text the emitters wrote before the builtin table existed, as hashes.
//!
//! Moving every builtin's spelling out of a `switch` and into a row has to
//! change nothing about what comes out, and "the existing tests still pass"
//! only proves that for what they happen to look at. So this holds the whole
//! of it: for every shader in `corpus.zig`, a hash of each of the six sources
//! - two stages in each of GLSL 3.30, GLSL ES 3.00 and HLSL 5.0 - taken from
//! the emitters as they were before, and compared with what they write now.
//!
//! If one of these fails on purpose - an emitter really is meant to write
//! something different - regenerate the hashes; do not loosen the test.

const std = @import("std");
const testing = std.testing;

const shader = @import("root.zig");
const corpus = @import("corpus.zig");

const Golden = struct {
    name: []const u8,
    /// GLSL vertex and fragment, ES vertex and fragment, HLSL vertex and
    /// fragment; Wyhash with seed zero over the source text.
    hashes: [6]u64,
};

const golden = [_]Golden{
    .{ .name = "sprites", .hashes = .{ 0xd4e03ffe421adc5e, 0xefa948e96e4150ae, 0x8a6089921a74d52e, 0xae8b9208d8e36de6, 0x4f44adee88a3bfb3, 0xf8f1438e91268ca7 } },
    .{ .name = "everything", .hashes = .{ 0x606f5c49ccc985d0, 0xdefe1bd3a15b2086, 0xd6942e9c2e5a576e, 0x27d3419a69dfea01, 0x9eae933a95e56d15, 0xe1bb4e97a937eece } },
    .{ .name = "demo", .hashes = .{ 0x9ab1563243e888e4, 0x700ea4897cf6eb30, 0x79ce2f4ec181f73d, 0x8ef708fb06a827d1, 0x77d5e3cef6269014, 0xccf98741c288951e } },
    .{ .name = "quad", .hashes = .{ 0x831896dddba449f8, 0x70c97a23eed888c3, 0x62ba87e4293f640, 0xe04e2455b3c1a39f, 0x17b347fb28132e12, 0x530aa6e021267347 } },
    .{ .name = "kitchen sink", .hashes = .{ 0xfa98ab061642773, 0x501dd15d98929718, 0x328d09b9b0966d, 0x1f88e4d9722c8668, 0x9bfb2a09c213cb72, 0x5d669120ce304da0 } },
    .{ .name = "many varyings", .hashes = .{ 0xfb9aa6a88907766d, 0xd46da5e3bb7bcb2b, 0x975bf3616c06a68d, 0x68f9f328cbedf6c3, 0xa2a8406aa7167442, 0xd9285d7f78f2e610 } },
    .{ .name = "loops and discard", .hashes = .{ 0xe64520f00eefbcd4, 0xdc73ae29eaa0f94d, 0x9b38fe2952325c03, 0x478de792ff0a7822, 0x2ac1975f5607170e, 0xbc8742f274729bac } },
    .{ .name = "matrix block", .hashes = .{ 0x122831074d707e7f, 0x486509ff24f55937, 0x2b6b35386fcd2fb0, 0xd4a8108465094eb0, 0x75824c1b25cfa885, 0x530dc857dffedab1 } },
    .{ .name = "index builtins", .hashes = .{ 0xce918fd5ca8fd160, 0xdfb2d4651d4901be, 0xc87569ec4c5f6566, 0x427716d8853c291f, 0x5b6d38e5acadf932, 0x75d3bb985c5600ed } },
    .{ .name = "promotions", .hashes = .{ 0xf29fb240ab884eb3, 0x1e41eeca1454edf, 0x6f1c998c4cbfde55, 0xb1d0cfbbfcd656c7, 0xce5acd071e148912, 0xd0d9f765b2654ad1 } },
    .{ .name = "swizzle assignment", .hashes = .{ 0x1cf15b463263a35f, 0x4b76c7879a38bcf1, 0x1d508b36b90cd340, 0x3b16b32a0adc0db2, 0x1c9454a197642e6f, 0x86379d418dce099c } },
    .{ .name = "selects and constants", .hashes = .{ 0x6ca50683d51bb854, 0x2d240828a4863c7, 0xcf7e791ff4c547b7, 0xa11b725d13d58a3, 0xb68153495cde5b9b, 0xb20ad94d982c4bb0 } },
};

test "the text emitters write what they wrote before the builtin table" {
    try testing.expectEqual(corpus.pinned, golden.len);
    var changed = false;
    for (corpus.all[0..corpus.pinned], golden) |entry, expected| {
        try testing.expectEqualStrings(entry.name, expected.name);

        var log: std.Io.Writer.Allocating = .init(testing.allocator);
        defer log.deinit();
        var module = shader.compile(testing.allocator, entry.source, &log.writer) catch |err| {
            std.debug.print("\n{s}: {s}\n", .{ entry.name, log.written() });
            return err;
        };
        defer module.deinit();

        const texts = [_][:0]const u8{
            module.glsl.vertex,    module.glsl.fragment,
            module.glsl_es.vertex, module.glsl_es.fragment,
            module.hlsl.vertex,    module.hlsl.fragment,
        };
        for (texts, expected.hashes, 0..) |text, hash, which| {
            const actual = std.hash.Wyhash.hash(0, text);
            if (actual != hash) {
                std.debug.print("\nthe text of `{s}` changed (source {d} of 6, hash 0x{x}):\n{s}\n", .{ entry.name, which, actual, text });
                changed = true;
            }
        }
    }
    if (changed) return error.TestUnexpectedResult;
}

const NewerGolden = struct {
    name: []const u8,
    /// Every stage's HLSL 6.6, one after the other, and every stage's
    /// SPIR-V; Wyhash with seed zero over the bytes.
    hlsl_66: u64,
    spirv: u64,
};

/// Every shader of the corpus, in its order.
const newer = [_]NewerGolden{
    .{ .name = "sprites", .hlsl_66 = 0xe0e8bae735d28853, .spirv = 0x484022216da0c034 },
    .{ .name = "everything", .hlsl_66 = 0xf80e6396c5c17bbb, .spirv = 0x78f44d798e8e3431 },
    .{ .name = "demo", .hlsl_66 = 0x9fe9e61ea1345c66, .spirv = 0x69258ee52c9bc06d },
    .{ .name = "quad", .hlsl_66 = 0xdc5c73bbb3ea205b, .spirv = 0xc70ff5fb63808ecb },
    .{ .name = "kitchen sink", .hlsl_66 = 0x8ecf013d9e8541e4, .spirv = 0xe78b10d5d209a296 },
    .{ .name = "many varyings", .hlsl_66 = 0xcfd9b6fc39169cba, .spirv = 0x670ce4e6ecb925bf },
    .{ .name = "loops and discard", .hlsl_66 = 0x7eb2acac851d706, .spirv = 0xf72de02d82b5e52f },
    .{ .name = "matrix block", .hlsl_66 = 0xf05ca9a3ee5fa826, .spirv = 0x6a243a7cfa94d46b },
    .{ .name = "index builtins", .hlsl_66 = 0xca83847ceb478d36, .spirv = 0x40df877a112ef142 },
    .{ .name = "promotions", .hlsl_66 = 0xea035a37358cda40, .spirv = 0xecbf1759f6dff0ef },
    .{ .name = "swizzle assignment", .hlsl_66 = 0x7af6464d21497e3e, .spirv = 0x5aab3be1880cc0bc },
    .{ .name = "selects and constants", .hlsl_66 = 0x5bf756d56d78765d, .spirv = 0xc3baa6f0f2185c47 },
    .{ .name = "vertex texture", .hlsl_66 = 0x1b2f2df81aac660d, .spirv = 0xf480034fac8286d },
    .{ .name = "flat varying", .hlsl_66 = 0xbd96cbfa35595cb5, .spirv = 0x8470025b0d03a131 },
    .{ .name = "derivative in a function", .hlsl_66 = 0x393ed3377eadd240, .spirv = 0x912cfeceaa1a89c },
    .{ .name = "matrix attribute", .hlsl_66 = 0xa091fb994e18f5c5, .spirv = 0x1c6a87d5655c77e4 },
    .{ .name = "loops without a condition", .hlsl_66 = 0x6ad66214ed721aea, .spirv = 0x238407a8226b07c6 },
    .{ .name = "shadow map", .hlsl_66 = 0x635e5ed0224c20b8, .spirv = 0x853ebee81ccb1b2d },
    .{ .name = "volume", .hlsl_66 = 0xbe83a37f777e4766, .spirv = 0x288faa80a8f15ee5 },
    .{ .name = "layered", .hlsl_66 = 0x75267cb63be22fe0, .spirv = 0x61902ff032be4c6a },
    .{ .name = "biased", .hlsl_66 = 0x558356611d5038ff, .spirv = 0x80c203a0bff04fa0 },
    .{ .name = "two targets", .hlsl_66 = 0x20409da8aeea9422, .spirv = 0x6a8f705d2654dcf1 },
    .{ .name = "seven targets", .hlsl_66 = 0xa2e9cc4e3ef51293, .spirv = 0xcafe87dc1a881ba1 },
    .{ .name = "hints", .hlsl_66 = 0x3f5359fab58e7299, .spirv = 0xa50cf449bd6e78fb },
    .{ .name = "particles", .hlsl_66 = 0x69ce3790417faa7e, .spirv = 0xcd643cf562c2bf82 },
    .{ .name = "histogram", .hlsl_66 = 0x43eb53e98cab0910, .spirv = 0x2c5a83383907dd22 },
    .{ .name = "images", .hlsl_66 = 0x56e0e2631543f36f, .spirv = 0xed16e4c7206985a1 },
    .{ .name = "atomics", .hlsl_66 = 0xc81069d32cd1ad47, .spirv = 0xbbb352ddc1ff31cd },
    .{ .name = "waves", .hlsl_66 = 0xf0e846dc747a0c04, .spirv = 0xae7be9ce029017c },
    .{ .name = "meshlets", .hlsl_66 = 0x2e7556e57fd680cf, .spirv = 0x9a2c05edeeccdea6 },
    .{ .name = "mesh lines", .hlsl_66 = 0xce025aa98b11c34c, .spirv = 0x484f925f18c9e46e },
    .{ .name = "bindless", .hlsl_66 = 0x70a7492b380eeff6, .spirv = 0x3e39c29c46cc9bd4 },
    .{ .name = "vertex pulling", .hlsl_66 = 0x71292faf935ef23e, .spirv = 0xe210d24480880a75 },
    .{ .name = "buffer writes", .hlsl_66 = 0x84d2dcc0835e85f9, .spirv = 0x2f082e5ad8615fea },
    .{ .name = "joints", .hlsl_66 = 0xb2a869db29a8ef00, .spirv = 0x8a36f4f667116abb },
    .{ .name = "rays", .hlsl_66 = 0x83c421b0b524bf43, .spirv = 0x6398f91d00b7d421 },
    .{ .name = "ray shadows", .hlsl_66 = 0x83ecfc62c67fea2, .spirv = 0x16f7f2a02107a8c3 },
};

test "every shader is the HLSL 6.6 and the SPIR-V it was" {
    const shaders = corpus.all ++ corpus.modern;
    var changed = newer.len != shaders.len;
    for (shaders, 0..) |entry, at| {
        var log: std.Io.Writer.Allocating = .init(testing.allocator);
        defer log.deinit();
        var module = shader.compileWith(testing.allocator, entry.source, &log.writer, .{ .targets = .modern }) catch |err| {
            std.debug.print("\n{s}: {s}\n", .{ entry.name, log.written() });
            return err;
        };
        defer module.deinit();

        var hlsl: std.hash.Wyhash = .init(0);
        var spirv: std.hash.Wyhash = .init(0);
        for (std.enums.values(shader.Stage)) |stage| {
            hlsl.update(module.output(.hlsl_66).text.of(stage));
            spirv.update(std.mem.sliceAsBytes(module.output(.spirv_vulkan).words.of(stage)));
        }
        const actual: NewerGolden = .{ .name = entry.name, .hlsl_66 = hlsl.final(), .spirv = spirv.final() };
        if (at < newer.len and actual.hlsl_66 == newer[at].hlsl_66 and actual.spirv == newer[at].spirv) continue;
        std.debug.print("\n    .{{ .name = \"{s}\", .hlsl_66 = 0x{x}, .spirv = 0x{x} }},", .{ entry.name, actual.hlsl_66, actual.spirv });
        changed = true;
    }
    if (changed) return error.TestUnexpectedResult;
}
