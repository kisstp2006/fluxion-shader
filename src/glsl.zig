// SPDX-License-Identifier: BSL-1.0

//! The tree, written out as GLSL: 3.30 core for desktop OpenGL, and 3.00 ES
//! for WebGL 2.
//!
//! **The two GLSLs differ only in their first lines.** ES wants `#version 300
//! es`, and it has no default precision for a float in the fragment stage, so
//! one is declared - `highp`, in both stages, because a uniform block seen by
//! both has to be seen at one precision. Everything else the emitter writes is
//! already inside what the two share: attributes placed with
//! `layout(location)`, one colour output, `std140` blocks bound by name, and
//! not one implicit conversion - the only one the language makes happens to
//! the literal, before anything is written. So there is one emitter and a
//! header that depends on which GLSL was asked for, and a test holds the rest
//! of the two to being the same text.
//!
//! The easier of the two languages, because it was designed around the same
//! ideas: a vertex stage writes `gl_Position`, attributes and varyings are
//! global, and a uniform block declared without an instance name puts its
//! fields in scope. What changes on the way out is small and named here:
//!
//! | This language | GLSL |
//! | --- | --- |
//! | `position` | `gl_Position` |
//! | `target` | an `out vec4` of the emitter's own |
//! | `vertex_index`, `instance_index` | `gl_VertexID`, `gl_InstanceID` |
//! | `frag_depth` | `gl_FragDepth`, set to `gl_FragCoord.z` first |
//! | `frag_coord` | `gl_FragCoord.xy` |
//! | `front_facing` | `gl_FrontFacing` |
//! | `sample(t, uv)` | `texture(t, uv)` |
//! | `sample_level(t, uv, lod)` | `textureLod(t, uv, lod)` |
//! | `sample_bias(t, uv, bias)` | `texture(t, uv, bias)` |
//! | `sample_compare(t, uv, depth)` | `textureLod(t, vec3(uv, depth), 0.0)` |
//! | `saturate(x)` | `clamp(x, 0.0, 1.0)` |
//! | `ddx`, `ddy` | `dFdx`, `dFdy` |
//! | `atan2(y, x)` | `atan(y, x)` |
//!
//! Uniform blocks and samplers are declared in both stages whether or not
//! that stage uses them: the two are linked into one program, and a block
//! that appears on one side only is still one block.

const std = @import("std");
const ast = @import("ast.zig");
const sema = @import("sema.zig");
const builtins = @import("builtins.zig");

const Emitter = struct {
    program: *const ast.Program,
    w: *std.Io.Writer,
    stage: sema.Where,
    depth: u32 = 1,

    const Error = std.Io.Writer.Error;

    fn indent(self: *Emitter) Error!void {
        for (0..self.depth) |_| try self.w.writeAll("    ");
    }
};

/// The name the emitter gives the fragment stage's colour output. Chosen
/// rather than `gl_FragColor`, which neither GLSL 3.30 core nor GLSL ES 3.00
/// has.
pub const target_name = "fluxion_target";

/// Which GLSL to write.
pub const Dialect = enum {
    /// GLSL 3.30 core: desktop OpenGL 3.3, what Fluxion RHI's `gl` backend
    /// takes.
    core,
    /// GLSL ES 3.00: WebGL 2, and OpenGL ES 3.0 on a phone. What Fluxion
    /// RHI's `webgl` backend takes.
    es,

    /// Everything before the first declaration.
    pub fn header(self: Dialect) []const u8 {
        return switch (self) {
            .core => "#version 330 core\n\n",
            // The version first, on the very first line: a WebGL 2 context
            // compiles a shader without it as GLSL ES 1.00, and complains
            // about `in` rather than about the missing line. The precisions
            // are the ones ES leaves out, stated for both stages alike.
            .es =>
            \\#version 300 es
            \\
            \\precision highp float;
            \\precision highp int;
            \\precision highp sampler2D;
            \\
            \\
            ,
        };
    }
};

/// What a shadow or volume sampler is declared with. ES gives
/// `sampler2DShadow` and `sampler3D` no precision of their own, so one is
/// written where they are declared - and in both GLSLs, where 3.30 reads it
/// and does nothing, so they stay one text.
fn precisionOf(ty: ast.Type) []const u8 {
    // A cube has a default in ES, and it is `lowp`: too little for a picture of light.
    return if (ty == .texture2d_shadow or ty == .texture3d or ty == .texture2d_array or ty == .texture_cube) "highp " else "";
}

/// Write one stage as GLSL 3.30 core.
pub fn emit(
    program: *const ast.Program,
    stage: sema.Where,
    w: *std.Io.Writer,
) std.Io.Writer.Error!void {
    return emitDialect(program, stage, .core, w);
}

/// Write one stage as GLSL ES 3.00, for WebGL 2.
pub fn emitEs(
    program: *const ast.Program,
    stage: sema.Where,
    w: *std.Io.Writer,
) std.Io.Writer.Error!void {
    return emitDialect(program, stage, .es, w);
}

/// Write one stage in either GLSL.
pub fn emitDialect(
    program: *const ast.Program,
    stage: sema.Where,
    dialect: Dialect,
    w: *std.Io.Writer,
) std.Io.Writer.Error!void {
    var e: Emitter = .{ .program = program, .w = w, .stage = stage };

    try w.writeAll(dialect.header());

    if (stage == .vertex) {
        for (program.attributes) |a| {
            try w.print("layout(location = {d}) in {s} {s};\n", .{ a.location, a.ty.glsl(), a.name });
        }
        if (program.attributes.len > 0) try w.writeByte('\n');
    }

    for (program.varyings) |v| {
        try w.print("{s} {s} {s};\n", .{
            if (stage == .vertex) "out" else "in",
            v.ty.glsl(),
            v.name,
        });
    }
    if (program.varyings.len > 0) try w.writeByte('\n');

    if (stage == .fragment and !program.depth_only) {
        try w.print("out vec4 {s};\n\n", .{target_name});
    }

    for (program.blocks) |b| {
        try w.print("layout(std140) uniform {s} {{\n", .{b.name});
        for (b.fields) |field| {
            if (field.count > 0) {
                try w.print("    {s} {s}[{d}];\n", .{ field.ty.glsl(), field.name, field.count });
            } else try w.print("    {s} {s};\n", .{ field.ty.glsl(), field.name });
        }
        try w.writeAll("};\n\n");
    }

    for (program.textures) |t| {
        try w.print("uniform {s}{s} {s};\n", .{ precisionOf(t.ty), t.ty.glsl(), t.name });
    }
    if (program.textures.len > 0) try w.writeByte('\n');

    for (program.constants) |c| {
        try w.print("const {s} {s} = ", .{ c.ty.glsl(), c.name });
        try expression(&e, c.value);
        try w.writeAll(";\n");
    }
    if (program.constants.len > 0) try w.writeByte('\n');

    for (program.privates) |p| try w.print("{s} {s};\n", .{ p.ty.glsl(), p.name });
    if (program.privates.len > 0) try w.writeByte('\n');

    // Prototypes first, so a function may call one declared after it.
    if (program.functions.len > 0) {
        for (program.functions) |f| {
            try signature(&e, f);
            try w.writeAll(";\n");
        }
        try w.writeByte('\n');
        for (program.functions) |f| {
            try signature(&e, f);
            try w.writeAll(" {\n");
            try body(&e, f.body);
            try w.writeAll("}\n\n");
        }
    }

    try w.writeAll("void main() {\n");
    const stage_body = if (stage == .vertex) program.vertex.?.body else program.fragment.?.body;
    // A depth written on one path and not on another is the rasterizer's
    // on the other, as it is on every target: GLSL leaves it undefined.
    if (stage == .fragment and sema.writesTo(stage_body, .frag_depth)) try w.writeAll("    gl_FragDepth = gl_FragCoord.z;\n");
    try body(&e, stage_body);
    try w.writeAll("}\n");
}

fn signature(self: *Emitter, f: ast.Function) Emitter.Error!void {
    try self.w.print("{s} {s}(", .{ f.returns.glsl(), f.name });
    for (f.params, 0..) |param, i| {
        if (i > 0) try self.w.writeAll(", ");
        try self.w.print("{s}{s} {s}", .{ precisionOf(param.ty), param.ty.glsl(), param.name });
    }
    try self.w.writeByte(')');
}

// -------------------------------------------------------------------------
// Statements
// -------------------------------------------------------------------------

fn body(self: *Emitter, statements: []const ast.Stmt) Emitter.Error!void {
    for (statements) |stmt| try statement(self, stmt);
}

fn statement(self: *Emitter, stmt: ast.Stmt) Emitter.Error!void {
    switch (stmt.kind) {
        .declare => |declared| {
            try self.indent();
            try self.w.print("{s} {s}", .{ declared.ty.glsl(), declared.name });
            if (declared.value) |value| {
                try self.w.writeAll(" = ");
                try expression(self, value);
            }
            try self.w.writeAll(";\n");
        },
        .assign => |assign| {
            try self.indent();
            try assignment(self, assign);
            try self.w.writeAll(";\n");
        },
        .expression => |call| {
            try self.indent();
            try expression(self, call);
            try self.w.writeAll(";\n");
        },
        .conditional => |branch| {
            try self.indent();
            try self.w.writeAll("if (");
            try expression(self, branch.cond);
            try self.w.writeAll(") {\n");
            self.depth += 1;
            try body(self, branch.then);
            self.depth -= 1;
            if (branch.otherwise) |otherwise| {
                try self.indent();
                try self.w.writeAll("} else {\n");
                self.depth += 1;
                try body(self, otherwise);
                self.depth -= 1;
            }
            try self.indent();
            try self.w.writeAll("}\n");
        },
        .loop => |it| {
            try self.indent();
            try self.w.writeAll("for (");
            if (it.init) |declared| {
                try self.w.print("{s} {s}", .{ declared.ty.glsl(), declared.name });
                if (declared.value) |value| {
                    try self.w.writeAll(" = ");
                    try expression(self, value);
                }
            }
            try self.w.writeAll("; ");
            if (it.cond) |cond| try expression(self, cond);
            try self.w.writeAll("; ");
            if (it.step) |step| try assignment(self, step);
            try self.w.writeAll(") {\n");
            self.depth += 1;
            try body(self, it.body);
            self.depth -= 1;
            try self.indent();
            try self.w.writeAll("}\n");
        },
        .while_loop => |it| {
            try self.indent();
            try self.w.writeAll("while (");
            try expression(self, it.cond);
            try self.w.writeAll(") {\n");
            self.depth += 1;
            try body(self, it.body);
            self.depth -= 1;
            try self.indent();
            try self.w.writeAll("}\n");
        },
        .ret => |value| {
            try self.indent();
            try self.w.writeAll("return");
            if (value) |expr| {
                try self.w.writeByte(' ');
                try expression(self, expr);
            }
            try self.w.writeAll(";\n");
        },
        .discard => {
            try self.indent();
            try self.w.writeAll("discard;\n");
        },
        .block => |inner| {
            try self.indent();
            try self.w.writeAll("{\n");
            self.depth += 1;
            try body(self, inner);
            self.depth -= 1;
            try self.indent();
            try self.w.writeAll("}\n");
        },
    }
}

fn assignment(self: *Emitter, assign: ast.Stmt.Assign) Emitter.Error!void {
    try expression(self, assign.target);
    try self.w.print(" {s} ", .{assign.op.spelling()});
    try expression(self, assign.value);
}

// -------------------------------------------------------------------------
// Expressions
// -------------------------------------------------------------------------

fn expression(self: *Emitter, expr: *const ast.Expr) Emitter.Error!void {
    switch (expr.kind) {
        .number => |number| try writeNumber(self.w, number),
        .boolean => |value| try self.w.writeAll(if (value) "true" else "false"),
        .name => |named| try name(self, named),
        .field => |f| {
            try expression(self, f.base);
            try self.w.print(".{s}", .{f.name});
        },
        .call => |called| try callExpr(self, called),
        .index => |index| {
            try expression(self, index.base);
            try self.w.writeByte('[');
            try expression(self, index.index);
            try self.w.writeByte(']');
        },
        .unary => |unary| {
            try self.w.writeByte('(');
            try self.w.writeAll(switch (unary.op) {
                .negate => "-",
                .not => "!",
                .bit_not => "~",
            });
            try expression(self, unary.operand);
            try self.w.writeByte(')');
        },
        .binary => |binary| {
            try self.w.writeByte('(');
            try expression(self, binary.lhs);
            try self.w.print(" {s} ", .{binary.op.spelling()});
            try expression(self, binary.rhs);
            try self.w.writeByte(')');
        },
        .ternary => |ternary| {
            try self.w.writeByte('(');
            try expression(self, ternary.cond);
            try self.w.writeAll(" ? ");
            try expression(self, ternary.then);
            try self.w.writeAll(" : ");
            try expression(self, ternary.other);
            try self.w.writeByte(')');
        },
    }
}

/// A whole number written where a float belongs comes out as one, rather than
/// leaning on a conversion both languages would do quietly.
pub fn writeNumber(w: *std.Io.Writer, number: ast.Expr.Number) std.Io.Writer.Error!void {
    try w.writeAll(number.bytes);
    // A whole number where a `uint` belongs says so.
    if (number.is_unsigned) {
        const last = number.bytes[number.bytes.len - 1];
        if (last != 'u' and last != 'U') try w.writeByte('u');
        return;
    }
    if (!number.is_float) return;
    for (number.bytes) |c| {
        if (c == '.' or c == 'e' or c == 'E') return;
    }
    try w.writeAll(".0");
}

fn name(self: *Emitter, named: ast.Expr.Name) Emitter.Error!void {
    switch (named.binding) {
        .position => try self.w.writeAll("gl_Position"),
        .target => try self.w.writeAll(target_name),
        .vertex_index => try self.w.writeAll("gl_VertexID"),
        .instance_index => try self.w.writeAll("gl_InstanceID"),
        .frag_depth => try self.w.writeAll("gl_FragDepth"),
        .frag_coord => try self.w.writeAll("gl_FragCoord.xy"),
        .front_facing => try self.w.writeAll("gl_FrontFacing"),
        else => try self.w.writeAll(named.text),
    }
}

fn callExpr(self: *Emitter, called: ast.Expr.Call) Emitter.Error!void {
    switch (called.target) {
        .construct => |ty| {
            try self.w.print("{s}(", .{ty.glsl()});
            try arguments(self, called.args);
            try self.w.writeByte(')');
        },
        .user, .unresolved => {
            try self.w.print("{s}(", .{called.name});
            try arguments(self, called.args);
            try self.w.writeByte(')');
        },
        .builtin => |which| try builtinCall(self, which, called.args),
    }
}

fn arguments(self: *Emitter, args: []const *ast.Expr) Emitter.Error!void {
    for (args, 0..) |arg, i| {
        if (i > 0) try self.w.writeAll(", ");
        try expression(self, arg);
    }
}

/// A builtin is written the way its row says GLSL spells it. There is no
/// `switch` on which builtin it is: see `builtins.table`.
fn builtinCall(self: *Emitter, which: ast.Builtin, args: []const *ast.Expr) Emitter.Error!void {
    const found = builtins.row(which);
    try builtins.writeCall(self.w, found.glsl, found.name, args, self, expression);
}
