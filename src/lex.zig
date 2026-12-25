// SPDX-License-Identifier: MIT OR Apache-2.0

//! Source into tokens: the C core's lexer (`fx_shader_tokenize`), with each
//! token's bytes as a slice of the source. What `compile` reads, and what a
//! program reads when it wants the shape of a shader without its meaning.

const std = @import("std");
const c = @import("c_api");

pub const Kind = enum {
    // Punctuation.
    l_paren,
    r_paren,
    l_brace,
    r_brace,
    l_bracket,
    r_bracket,
    comma,
    semicolon,
    colon,
    dot,
    question,
    plus,
    minus,
    star,
    slash,
    percent,
    plus_equal,
    minus_equal,
    star_equal,
    slash_equal,
    equal,
    equal_equal,
    bang,
    bang_equal,
    less,
    less_equal,
    greater,
    greater_equal,
    and_and,
    or_or,
    amp,
    pipe,
    caret,
    tilde,
    less_less,
    greater_greater,
    amp_equal,
    pipe_equal,
    caret_equal,
    less_less_equal,
    greater_greater_equal,

    // Names and literals.
    identifier,
    number,

    // Keywords.
    kw_attribute,
    kw_varying,
    kw_uniform,
    kw_const,
    kw_private,
    kw_vertex,
    kw_fragment,
    kw_if,
    kw_else,
    kw_for,
    kw_while,
    kw_return,
    kw_discard,
    kw_true,
    kw_false,

    eof,

    /// `"Base colour"`, its quotes with it: what a hint is told.
    quoted,

    /// What to call this in a message, as a reader would say it.
    /// What a message calls it: "`(`", "a name", "the end of the source".
    pub fn describe(self: Kind) []const u8 {
        return std.mem.span(c.fx_shader_token_describe(@backingInt(self)));
    }
};

pub const Token = struct {
    kind: Kind,
    /// The bytes exactly as written, for names and numbers. Points into the
    /// source, which outlives every token.
    bytes: []const u8,
    /// Where it started, for `Parser.locationAt`.
    offset: u32,

    /// True when a number was written with a decimal point or an exponent,
    /// which is what decides whether `3` may be spelled `3` or has to become
    /// `3.0` in the emitted source.
    pub fn isFloatLiteral(self: Token) bool {
        // Hex is whole, and its digits have an `e` among them.
        if (std.mem.startsWith(u8, self.bytes, "0x") or std.mem.startsWith(u8, self.bytes, "0X")) return false;
        return std.mem.findAny(u8, self.bytes, ".eE") != null;
    }

    /// A whole number written with a `u`.
    pub fn isUnsignedLiteral(self: Token) bool {
        return self.bytes.len > 0 and (self.bytes[self.bytes.len - 1] == 'u' or self.bytes[self.bytes.len - 1] == 'U');
    }
};

pub const Error = error{
    /// A byte that begins nothing this language has.
    UnexpectedByte,
    /// `1.2.3`, or `1e` with no digits after it.
    MalformedNumber,
    /// A `/*` that reaches the end of the file.
    UnterminatedComment,
    UnterminatedText,
};

/// Where lexing stopped, when it stopped badly.
pub const Failure = struct {
    err: Error,
    offset: u32,
};

/// Every token of `source`, the last one `eof`, in memory from `gpa` that
/// the caller frees. On a mistake, `failure` says which and where.
pub fn tokenize(
    gpa: std.mem.Allocator,
    source: []const u8,
    failure: *Failure,
) (Error || std.mem.Allocator.Error)![]Token {
    // A token is four bytes of source or more, mostly; ask again when not.
    // The C core writes its small tokens into the top of the array, and they
    // become `Token`s from the bottom up, never overtaking what is unread.
    var cap = source.len / 4 + 16;
    while (true) {
        const tokens = try gpa.alloc(Token, cap);
        const raw: [*]c.fx_shader_token = @ptrCast(@alignCast(std.mem.sliceAsBytes(tokens)[(@sizeOf(Token) - @sizeOf(c.fx_shader_token)) * cap ..].ptr));
        var count: usize = 0;
        var err: u32 = 0;
        var offset: u32 = 0;
        const status = c.fx_shader_tokenize(source.ptr, source.len, raw, cap, &count, &err, &offset);
        if (status != c.FX_SHADER_OK or count > cap) gpa.free(tokens);
        if (status == c.FX_SHADER_COMPILE_FAILED) {
            failure.* = .{ .offset = offset, .err = switch (err) {
                c.FX_SHADER_LEX_UNEXPECTED_BYTE => error.UnexpectedByte,
                c.FX_SHADER_LEX_MALFORMED_NUMBER => error.MalformedNumber,
                c.FX_SHADER_LEX_UNTERMINATED_TEXT => error.UnterminatedText,
                else => error.UnterminatedComment,
            } };
            return failure.err;
        }
        if (status != c.FX_SHADER_OK) return error.OutOfMemory;
        if (count > cap) {
            cap = count;
            continue;
        }
        for (tokens[0..count], raw[0..count]) |*token, t| token.* = .{
            .kind = @fromBackingInt(@intCast(t.kind)),
            .bytes = source[t.offset..][0..t.length],
            .offset = t.offset,
        };
        return gpa.realloc(tokens, count);
    }
}

// -------------------------------------------------------------------------
// Tests
// -------------------------------------------------------------------------

const testing = std.testing;

fn kindsOf(source: []const u8) ![]Kind {
    var failure: Failure = undefined;
    const tokens = try tokenize(testing.allocator, source, &failure);
    defer testing.allocator.free(tokens);
    const kinds = try testing.allocator.alloc(Kind, tokens.len);
    for (tokens, kinds) |token, *kind| kind.* = token.kind;
    return kinds;
}

test "the shapes of the language come out as themselves" {
    const kinds = try kindsOf("vertex { position = vec4(corner, 0.0, 1.0); }");
    defer testing.allocator.free(kinds);
    try testing.expectEqualSlices(Kind, &.{
        .kw_vertex, .l_brace,    .identifier, .equal,   .identifier,
        .l_paren,   .identifier, .comma,      .number,  .comma,
        .number,    .r_paren,    .semicolon,  .r_brace, .eof,
    }, kinds);
}

test "the two-character operators are one token each" {
    const kinds = try kindsOf("a <= b && c != d || e >= f += 1 -= 2 *= 3 /= 4 == 5");
    defer testing.allocator.free(kinds);
    try testing.expectEqualSlices(Kind, &.{
        .identifier, .less_equal, .identifier,  .and_and,     .identifier,
        .bang_equal, .identifier, .or_or,       .identifier,  .greater_equal,
        .identifier, .plus_equal, .number,      .minus_equal, .number,
        .star_equal, .number,     .slash_equal, .number,      .equal_equal,
        .number,     .eof,
    }, kinds);
}

test "comments are not tokens" {
    const kinds = try kindsOf(
        \\// a line
        \\a /* and a block
        \\   over two lines */ b
    );
    defer testing.allocator.free(kinds);
    try testing.expectEqualSlices(Kind, &.{ .identifier, .identifier, .eof }, kinds);
}

test "a number keeps the text it was written as" {
    var failure: Failure = undefined;
    const tokens = try tokenize(testing.allocator, "1 2.5 3e2 4.0e-3", &failure);
    defer testing.allocator.free(tokens);

    try testing.expectEqualStrings("1", tokens[0].bytes);
    try testing.expect(!tokens[0].isFloatLiteral());
    try testing.expectEqualStrings("2.5", tokens[1].bytes);
    try testing.expect(tokens[1].isFloatLiteral());
    try testing.expectEqualStrings("3e2", tokens[2].bytes);
    try testing.expect(tokens[2].isFloatLiteral());
    try testing.expectEqualStrings("4.0e-3", tokens[3].bytes);
}

test "a swizzle on a number is a malformed number, not three tokens" {
    var failure: Failure = undefined;
    try testing.expectError(error.MalformedNumber, tokenize(testing.allocator, "1.2.3", &failure));
    try testing.expectEqual(@as(u32, 0), failure.offset);
    try testing.expectError(error.MalformedNumber, tokenize(testing.allocator, "  1e", &failure));
    try testing.expectEqual(@as(u32, 2), failure.offset);
}

test "a byte that begins nothing is named where it is" {
    var failure: Failure = undefined;
    try testing.expectError(error.UnexpectedByte, tokenize(testing.allocator, "a # b", &failure));
    try testing.expectEqual(@as(u32, 2), failure.offset);
    try testing.expectError(error.UnexpectedByte, tokenize(testing.allocator, "a @ b", &failure));
}

test "a text in quotes is one token, and one that never ends says so" {
    var failure: Failure = undefined;
    const tokens = try tokenize(testing.allocator, "name(\"a \\\"b\\\" /* c\")", &failure);
    defer testing.allocator.free(tokens);
    try testing.expectEqual(@as(usize, 5), tokens.len);
    try testing.expectEqual(Kind.quoted, tokens[2].kind);
    try testing.expectEqualStrings("\"a \\\"b\\\" /* c\"", tokens[2].bytes);
    try testing.expectError(error.UnterminatedText, tokenize(testing.allocator, "a \"b\nc\"", &failure));
    try testing.expectEqual(@as(u32, 2), failure.offset);
}

test "a block comment that never ends says so" {
    var failure: Failure = undefined;
    try testing.expectError(error.UnterminatedComment, tokenize(testing.allocator, "a /* forever", &failure));
    try testing.expectEqual(@as(u32, 2), failure.offset);
}

test "keywords are keywords and everything else is a name" {
    const kinds = try kindsOf("attribute varying uniform const private vertex fragment if else for while return discard true false vec4");
    defer testing.allocator.free(kinds);
    try testing.expectEqualSlices(Kind, &.{
        .kw_attribute, .kw_varying, .kw_uniform, .kw_const,   .kw_private, .kw_vertex,
        .kw_fragment,  .kw_if,      .kw_else,    .kw_for,     .kw_while,   .kw_return,
        .kw_discard,   .kw_true,    .kw_false,   .identifier, .eof,
    }, kinds);
}
