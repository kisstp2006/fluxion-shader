// SPDX-License-Identifier: MIT OR Apache-2.0

//! What GLSL the library writes, for a program that puts GLSL of its own
//! beside it: the two dialects and their first lines. The emitter is the C
//! core's (`Code/ShaderCompiler/Implementation/glsl.c`).

const std = @import("std");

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
