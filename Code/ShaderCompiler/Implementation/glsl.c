/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* The tree as GLSL: 3.30 core for desktop OpenGL, 3.00 ES for WebGL 2;
   the two differ only in their first lines. */
#include "internal.h"

void emit_glsl(const Program *p, int stage, bool es, Buf *w) {
    E state = { p, w, stage, false, 1, 0, 0 }, *e = &state;
    put(w, es ? "#version 300 es\n\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n\n" : "#version 330 core\n\n");
    if (stage == WHERE_VERTEX) {
        for (uint32_t i = 0; i < p->nattributes; i++) {
            put(w, "layout(location = ");
            put_u(w, p->attributes[i].slot);
            PUT(w, ") in ", type_glsl[p->attributes[i].ty], " ");
            put_str(w, p->attributes[i].name);
            put(w, ";\n");
        }
        if (p->nattributes) put_c(w, '\n');
    }
    for (uint32_t i = 0; i < p->nvaryings; i++) {
        PUT(w, stage == WHERE_VERTEX ? "out " : "in ", type_glsl[p->varyings[i].ty], " ");
        put_str(w, p->varyings[i].name);
        put(w, ";\n");
    }
    if (p->nvaryings) put_c(w, '\n');
    /* More than one colour needs each output placed: GLSL ES leaves none to the linker once there are two. */
    if (stage == WHERE_FRAGMENT && !p->depth_only) {
        for (uint32_t n = 0; n < MOST_COLOURS; n++) {
            if (!(p->colours & (1u << n))) continue;
            if (p->colours > 1) {
                put(w, "layout(location = ");
                put_u(w, n);
                put(w, ") ");
            }
            put(w, "out vec4 ");
            put_colour(w, n);
            put(w, ";\n");
        }
        put_c(w, '\n');
    }
    for (uint32_t i = 0; i < p->nblocks; i++) {
        const Block *b = &p->blocks[i];
        put(w, "layout(std140) uniform ");
        put_str(w, b->name);
        put(w, " {\n");
        for (uint32_t j = 0; j < b->nfields; j++) {
            PUT(w, "    ", type_glsl[b->fields[j].ty], " ");
            put_str(w, b->fields[j].name);
            if (b->fields[j].count) {
                put_c(w, '[');
                put_u(w, b->fields[j].count);
                put_c(w, ']');
            }
            put(w, ";\n");
        }
        put(w, "};\n\n");
    }
    for (uint32_t i = 0; i < p->ntextures; i++) {
        PUT(w, "uniform ", text_precision(p->textures[i].ty), type_glsl[p->textures[i].ty], " ");
        put_str(w, p->textures[i].name);
        put(w, ";\n");
    }
    if (p->ntextures) put_c(w, '\n');
    text_declarations(e, "const ", "");
    text_functions(e, false);
    put(w, "void main() {\n");
    const Body *b = &p->stages[stage].body;
    /* A depth written on one path is the rasterizer's on the others. */
    if (stage == WHERE_FRAGMENT && writes_to(b, BIND_FRAG_DEPTH)) put(w, "    gl_FragDepth = gl_FragCoord.z;\n");
    text_body(e, *b);
    put(w, "}\n");
}

